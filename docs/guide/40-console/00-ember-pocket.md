# Ember Pocket: the retro console

Ember Pocket is a tiny handheld that lives in your browser. You play games on it, and you make them yourself: the code of
a game stands beside it.

**Your first game, in four steps:**

1. **Make it.** Press the name of the game over the code (on a phone: **More**, then the name), then **New game**. It is yours:
   a small spark that moves with the arrows.
2. **Change a line.** Near the end of the code stands `cls(1);`. It paints the whole screen in colour 1, a dark night. Write
   `cls(9);` instead.
3. **See it.** Half a second after you stop typing the night is red. The game did not start again, it went on. A mistake does no
   harm: the game runs on as it was, and the line under the code says what is wrong and where.
4. **Share it.** Press **Share**, then **Copy link**: whoever has the link can play it. **Publish** puts it into the Market, where
   everybody finds it (the [Market guide](12-cart-market.md)).

After that: every game that comes with the console can be opened, read and changed. Good ones to begin with are `HELLO` (a short
starter), `LAST EMBER` (an endless runner), `HOMEFIRE` (a cosy house-and-pet game) and `WARMLINGS` (a swap-and-merge puzzle with
friends who live on the board).

| On the page | What is there |
|---|---|
| The row with the game's name | Pause, Restart, **Share**, and a menu of the three dots: the original back, Download, Keep playing while I edit, the interpreter, About |
| The tabs under it | **Code**, **Sprites**, **Map**, **Palette**, **Music**, **Saves**, **Docs** and **Log** (it shows a mark when something is wrong). Undo and Redo of the last change of the game stand at the end of that row, and Ctrl+Z takes it back from every tab |
| The buttons on the handheld | the keys (?), the sound (or the key M), and the look of the screen with the volume |
| On a phone | the same, in the bar at the bottom: Play, Code, Saves, Docs and **More** |

**Install it as an app.** The published site is a Progressive Web App. Chrome, Edge and other browsers offer Install in the
address bar or the menu, and on an iPhone or iPad Share > Add to Home Screen does the same. The installed app opens in its own
window and, once it has loaded, runs offline: every cart, the editor and the Docs are kept on the device. Only the web font needs
the network, and without it the page uses your system fonts. A new version of the page takes over the next time you open the app,
never while a game is running. Saves stay per address (section 8): on a computer or an Android phone the installed app shares
them with the browser, but Safari keeps a Home Screen app's data apart, so move saves with **Saves > Save them to a file** and
**Bring in a file**. A copy of the page on another address, or one run from a dev server, is an ordinary page and not an app.

## 1. The shape of a cart

In the guide a game is also called a *cart*, as on the handhelds of old. A cart is one `.ember` file, or several that belong together.
The console is the model EP-16.

```ember
global x: i64 = 76;

fn load_sprites() {
    sprite(r"""
        ..dd..
        dceecd
        .dccd.
    """, 0);
}

@entry                       // runs once, on a cold start
fn boot() -> i64 {
    load_sprites();
    return 1;                // returning 0 or less means "do not start"
}

@on_reload                   // runs after every hot swap (never on a cold start)
fn reloaded() {
    load_sprites();          // so edited pixel art shows up without a reset
}

@on_tick                     // runs 60 times a second
fn tick() {
    cls(1);
    spr(0, x, 60, 0);
}
```

| Annotation | When it runs | Notes |
|---|---|---|
| `@entry` | once per **cold start** (page load, Restart, switching carts, or turning off **Keep playing while I edit**) | optional; may return an integer or bool: `<= 0` declines to start |
| `@on_reload` | after every **hot swap** | optional; no arguments; use it to redefine sprites |
| `@on_tick` | every frame, 60 times a second | optional but expected; without it nothing runs each frame |

Only one function may carry each annotation. A coroutine (`yield`) function cannot be a host entry point.

### What a game has, and what it has not

- **Screen:** 160 x 144 pixels, 16 colours (the console palette, or the 16 your cart picks with `palette`), drawn at a fixed 60 Hz.
- **Sandboxed:** a cart has no files, no strings (only string literals, passed straight to a native), no
  network and no clock. It can only call the console natives listed below and the pure `ext_math` functions.
- **Fair:** every tick has a work budget. A runaway loop traps (stops with a message and a line number); it
  cannot freeze the page.

### What happens when you edit

- A hot swap **keeps the current values of every non-`const` global**. The running game carries on.
- Function bodies, `const` values and sprite art (through `@on_reload`) change immediately.
- A changed global **initializer** (`global speed: i64 = 384` becomes `400`) takes effect only after Restart,
  because the global keeps its current value. Make a value live-tunable by declaring it `const`.
- Changing a global's type, size or struct layout resets just that global. This includes adding, removing,
  reordering or retyping a field of a struct used in a fixed array (editing `struct Haz` resets `hz: Haz[8]`),
  and changing an enum's backing type or turning a struct into an enum of the same name.
- Adding a new global is fine: it starts at its initializer value and the rest keeps running.
- Keep state you want kept in plain values and fixed arrays (`T[N]`), never slices.
- If the new code does not compile, the last good build keeps running, and the errors show in the editor
  (a mark in the gutter, a tinted line and a message with a hint). Sprites, the pen, the camera, the
  random-number state and the depth state (mode, pen depth, buffer, hidden count and sprite depth maps)
  survive a hot swap; a cold start clears them. A trap keeps them too, so set the depth mode at the start
  of every frame (see Depth, in section 3).
- If the code compiles but **traps** while running, ticking stops, the screen shows `TRAP` with the message
  and a line number, and you choose **Resume** (when the trap came from `@on_tick` or `@on_reload`) or
  **Restart**. Editing to a fix swaps it in and clears the trap automatically.

## 2. The screen and the palette

The framebuffer is 160 x 144, one byte per pixel, a palette index from 0 to 15. The origin is the top-left
corner and y grows downward. Anything off screen is clipped, never an error.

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

Indices 0 to 7 are a blue-grey ramp, 8 to 14 the fire ramp, and 15 the one cool accent. That is the **console
palette**: every cart starts in it, and a cart that never calls `palette` looks as it always did. A game that wants
greens, purples or a cold night can register its own 16 colours at start-up (see Palette in section 3); the numbers
0 to 15 stay what the drawing calls use, only the colour shown for each changes.

**The screen.** The player picks the look with the button for screen and sound on the handheld: Off, Crisp, Soft LCD (the default) or Warm
glow. Crisp is clean pixels with a tight halo on SPARK and GLOW; Soft LCD adds a faint cell grid, a vignette and soft
halos; Warm glow makes the whole fire ramp glow. They never change a stored colour, so `pget` and the framebuffer are
the same in every look. **Off is the exact palette above**, with nothing added. A cart cannot choose the look, but it
can set the screen's **backlight** (see `backlight` in section 3), which dims every ambient pixel in every look
(pixels drawn under `light()` keep their own level).
The Screen popover also holds the **Console shell** choice for the web page: Auto (the cart's `// @cart.shell:` header, see
Cart Headers on the Cart Market page, decides), Pocket (the classic EP-16) or Plus (the EP-16+ with two analog sticks, X Y,
L1 L2 R1 R2 and L3 R3 on screen). `?console=plus` or `?console=pocket` in the page address does the same and wins. On a
phone held sideways both become a wide handheld that fills the screen: the picture in the middle, the buttons left and right of
it, and the code behind the round `</>` button. Upright the Plus is as wide as the classic one, so its game screen is never smaller.
The native app (`ember_pocket_native`, the Linux handheld and desktop build) has the same looks, drawn by the same
shaders: it starts in Soft LCD, **F3** (or a quick **L1 + R1** press on a gamepad) cycles them, and `--display
off|crisp|soft|glow` (or `EMBER_POCKET_DISPLAY`) picks one at start. The cell grid needs a screen scale of 3x or more.

**The drawing model.** The device has a *pen colour* (default 7), a *camera offset* (default 0, 0), a *text
cursor* (x, y and a newline-return x; default 0, 0, 0), a *text scale* (default 1) and a *palette remap*
table (default identity), and a *depth mode* with a *pen depth* (default off; see Depth in section 3).

- `color(c)` sets the pen. `rect`, `rectb`, `line`, `circ`, `circb` and `text` draw in the pen colour;
  `pset` and `spr` take their colour from the arguments or the sprite.
- Every coordinate-taking draw call except `cls` subtracts the camera, so `camera(sx, 0)` shakes the whole
  scene. `cls` ignores the camera.
- Every pixel written goes through the remap: `pal(12, 9)` makes everything you draw afterwards in colour
  12 come out as colour 9, until `palreset()`. Colours are masked with `& 15`.
- Inputs are clamped before any arithmetic (positions to -4096..4096, sizes to 0..4096, `line` endpoints to
  -1024..1024, `circ` radius to 0..200, `textscale` to 1..4, `zdepth`/`ztent` to -4096..4096, `zclear` to
  0..255), so wild values never overflow.

## 3. The natives

All parameters and results are `i64` (or `bool` for `btn`/`btnp`, `u8[]` for strings). Every native is a
plain function call; none is a method.

### Screen

| Signature | What it does |
|---|---|
| `cls(c: i64)` | fill the whole screen with colour `c` (ignores the camera) |
| `color(c: i64)` | set the pen colour to `c & 15` |
| `pset(x: i64, y: i64, c: i64)` | set one pixel to colour `c` |
| `pget(x: i64, y: i64) -> i64` | read the colour index at (x, y) after the camera; 0 off screen or on a pixel drawn by a shader |
| `rect(x: i64, y: i64, w: i64, h: i64)` | filled rectangle in the pen colour; nothing if `w <= 0` or `h <= 0` |
| `rectb(x: i64, y: i64, w: i64, h: i64)` | 1-pixel rectangle outline in the pen colour |
| `line(x0: i64, y0: i64, x1: i64, y1: i64)` | line, both ends inclusive, in the pen colour |
| `circ(x: i64, y: i64, r: i64)` | filled circle; `r = 0` is one pixel |
| `circb(x: i64, y: i64, r: i64)` | circle outline |
| `pal(c: i64, to: i64)` | from now on, drawing colour `c` produces colour `to` |
| `palreset()` | undo every `pal` |
| `camera(x: i64, y: i64)` | subtract (x, y) from later draw coordinates |
| `backlight(level: i64)` | screen backlight, 0 to 100 (clamped); 100 is normal, 0 is black. Dims every ambient pixel on the screen (pixels drawn under `light` keep their own level); see Backlight below |
| `light(level: i64)` | the light level of what you draw next, 0 to 100; pixels drawn under it show at that level whatever the backlight; -1 goes back to following the backlight; see Light below |
| `palette(data: u8[]) -> i64` | set all 16 colours and their glow from a text of 16 `RRGGBB[*0-6][:NAME]`; 1 ok, 0 bad text (one Log line, nothing changes); see Palette below |
| `palette_fade(data: u8[], t: i64) -> i64` | show the mix of the `palette` colours (t 0) and `data` (t 256), t clamped; the base never moves; 1 ok, 0 bad text |
| `palette_set(i: i64, rgb: i64)` | show `0xRRGGBB` in slot `i & 15` until the next `palette` or `palette_fade` |
| `palette_ui(slot: i64) -> i64` | the slot of your palette to use where a console screen uses `slot` (a readable colour in any palette) |

> **TIP:** Draw the whole frame in `@on_tick`, starting with `cls(c)`.

### Sprites

| Signature | What it does |
|---|---|
| `sprite(data: u8[], id: i64) -> i64` | define sprite `id` (0..63) from hex art; returns 1 if ok, 0 if rejected (the old sprite stays and one line goes to the log) |
| `spr(id: i64, x: i64, y: i64, flags: i64)` | draw sprite `id` with its top-left at (x, y); flags: bit 0 flip-x (1), bit 1 flip-y (2), bit 2 double size (4); transparent pixels are skipped; an empty or bad id draws nothing |
| `spr_fit(id: i64, x: i64, y: i64, w: i64, h: i64, flags: i64)` | draw sprite `id` `w` pixels wide and `h` pixels high (up to 4096), its top-left at (x, y): for things that come nearer. Every pixel of the box shows the sprite pixel under its middle, so a box of the sprite's own size is `spr`; flags 1 and 2 mirror as in `spr`, 8 draws only every second pixel, like a chessboard, so what is behind shows through; the palette map, the light pen, the camera and depth work as in `spr`. The visible part of the box is charged like a `rect` of that size |
| `sget(id: i64, x: i64, y: i64) -> i64` | one pixel of sprite `id` as it was defined (before any flip or palette map): its colour 0 to 15, or -1 where the pixel is clear, outside the sprite, or the sprite is empty. Also in a `@shader` (see GPU Shaders) |

> **TIP:** Define your sprites in a function that both `@entry` and `@on_reload` call, so editing the art
> shows on screen at once.

### Depth

Depth is opt-in: with `zmode(0)` (the default) nothing below changes how anything draws. The screen keeps a
second, hidden 160 x 144 buffer of depth values 0..255 (bigger is nearer). Every draw has a *pen depth*; with a
mode set, each pixel is compared with the buffer before it is drawn. Use it for scenes where a drawing order
cannot get the overlaps right, such as a character walking behind some furniture and in front of other pieces.

| Signature | What it does |
|---|---|
| `zmode(m: i64)` | depth mode, `m & 15`, bit flags: 1 = write depth, 2 = FRONT (draw where the pen depth is at least the stored depth), 4 = BEHIND (draw where it is below), 8 = no colour (draws nothing to the screen; add 1, as in 9, to write only the depth). Neither 2 nor 4: no test. `0` = off. Useful values: 3 test and write, 2 test only, 4 draw only the hidden parts, 9 stamp depth without drawing |
| `zclear(z: i64)` | fill the buffer with `z` (clamped 0..255) and reset the `zhidden` count. Ignores the camera and the mode; costs like `cls` |
| `zdepth(z: i64)` | pen depth for later draws: the constant `z` (clamped -4096..4096) |
| `ztent(x: i64, z: i64, kl: i64, kr: i64)` | pen depth `z` at draw column `x` (the camera is subtracted when you draw), falling by `kl / 16` per pixel to the left and `kr / 16` per pixel to the right. Slopes are signed: `(16, 16)` is a tent, `(16, -16)` a ramp that rises to the right, `(-16, -16)` a V, `(0, 0)` flat. All four values are clamped to -4096..4096; only the final per-pixel value is clamped to 0..255 |
| `zsprite(data: u8[], id: i64) -> i64` | depth map for sprite `id`, same size as the sprite (section 4); returns 1 if ok, 0 if rejected (the old map stays and one line goes to the log) |
| `zget(x: i64, y: i64) -> i64` | the stored depth at (x, y) after the camera; 0 off screen |
| `zhidden() -> i64` | how many pixel visits of tested draws (modes with the 2 or 4 flag set, `m & 6`) had a pen depth below the stored depth, drawn or not, since the last `zclear` |

Rules:

- `zdepth` and `ztent` both set the pen depth; the later call wins. The pen depth is read at draw time, so the
  camera is whatever it is when you draw.
- A tie passes FRONT: a later draw at the same depth wins, as in painter order. BEHIND is the exact opposite.
- `cls` ignores depth entirely (it neither tests nor writes). Text, `num` and `numz` are tested like any draw.
- `zhidden` is a plain query that only ever counts up between clears, so measure one group of draws by
  difference: `let h = zhidden(); draw_body(); let covered = zhidden() - h;`. A pixel visited twice (the
  corners of `rectb`) counts twice.
- Slopes are in 1/16 of a depth unit per pixel, so pick units that keep the whole visible scene within 256.
- The mode, pen depth, buffer, count and depth maps are kept across a hot swap and after a trap, like `pal` and
  `camera`, and cleared only by a cold start. Begin every frame with `cls(c); zmode(0); zclear(0);` and call
  `zmode(0)` again before drawing the HUD.
- The names `zmode`, `zclear`, `zdepth`, `ztent`, `zsprite`, `zget` and `zhidden` are natives now: a cart
  function with one of these names is no longer called.

A worked example: a far wall, a near post and a bar between them. With depth on, the order of the three
draws does not matter.

```ember
cls(1); zmode(0); zclear(0);
zmode(3);                    // test and write
zdepth(40);  color(5);  rect(20, 60, 100, 12);          // the wall, far
zdepth(90);  color(9);  rect(60, 40, 8, 40);            // the post, nearer: it stays in front whatever the order
zdepth(60);  color(12); rect(40, 62, 60, 4);            // a bar between them: over the wall, behind the post
zmode(0);                    // the HUD is drawn without depth
```

> **TIP:** Begin every frame with `cls(c); zmode(0); zclear(0);` and call `zmode(0)` again before the HUD:
> depth state survives hot swaps and traps.

### Backlight

`backlight(level)` is the screen's brightness, a number from 0 to 100 (anything outside is clamped; 100 is the
default and shows the palette exactly). Each shown colour channel is `(c * level + 50) / 100`, so `backlight(50)`
looks half as bright. The cart's pixels are not touched: `pget`, the stored colour indices and the frame hash are
the same at every level, and `pal` and `backlight` compose (`pal` picks the colour, `backlight` dims it).

- **The last call in a tick wins.** The screen has one backlight, read after the tick. Set it once per frame, or
  when the scene changes. There is no getter; keep the level in a global if you need it.
- **A hot swap and a trap keep it; a cold start resets it.** Restart, a forced cold load and a crash then Restart all
  restore 100. So if you delete your `backlight` line, the screen stays dim until Restart: set it every frame, or in
  `@on_reload`. The IDE shows a "backlight N%" chip once the level has stayed under 15 for a second.
- **The text dims with the rest.** The HUD is part of the screen, so keep the level at 55 or more while text must
  be read (the player's Floor setting does the same for them).
- **It is a dimmer, not more colours.** At 30 the darkest steps of the ramp merge, and AMBER, GLOW and SPARK go
  brown, olive and grey: 11 colours can be told apart, against 16 at 100. Use it for fades, dusk, storms and
  lights out. For more colours at once, mix levels with `light` (next section).
- A cart function named `backlight` is no longer called, because the name is a native now: a draft of yours
  with `fn backlight` either fails to compile (a different signature) or is replaced by the native.

A worked storm fade for LAST EMBER: dim the screen as the storm builds and bring it back with the lightning.

```ember
global dim: i64 = 100;
// call this every frame (or set the level in @on_reload), so the level is right after a hot swap
fn fade_to(target: i64) {
    if (dim > target) { dim = max_i64(target, dim - 2); }
    else if (dim < target) { dim = min_i64(target, dim + 4); }
    backlight(dim);
}
// storm building: fade_to(55);   after the strike: fade_to(100);
```

### Light

`light(level)` gives each pixel you draw its own light level, so a lamp can stay bright in a dark room. It is
the only way to put more than 16 colours' worth of range on one screen: a room at backlight 30 with its lights at
100 shows 25 to 28 distinguishable colours.

- **`light` is opt-in.** The hidden light plane (one byte per screen pixel) does not exist for your cart until its
  first `light()` call. A cart that never calls it runs exactly as before.
- **It latches when you draw.** Every pixel written from now on stores the level: `pset`, `rect`, `rectb`, `line`,
  `circ`, `circb`, `spr`, `text`, `num`, `numz` and `cls`. `cls` fills the whole plane with the current level.
  A pixel the depth test rejects, or a draw in a depth-only mode (`zmode` bit 8), writes no colour and keeps its
  old light.
- **Levels.** 0 to 100 is stored as given (above 100 counts as 100). A negative level means *ambient*, which is
  the default: the pixel follows the backlight. A pixel with a level shows at that level whatever the backlight.
- **Call `light(-1)` before `cls`** unless the whole screen should be lit: `cls` fills the plane with the current
  level, so a `light(100)` left over from the HUD would make the next frame's background a light.
- **State.** A hot swap and a trap keep the plane and the level. A cold start (Restart, a forced cold load) turns
  the plane off again. `pget`, the stored colours and the frame hash are not affected.
- A cart function named `light` is no longer called (the name is a native), like `backlight`.

The HOMEFIRE tile pattern: lit tiles at 100, half-lit tiles at 60, dark tiles and the sky at the backlight, and
Wick, the lamp fire and the HUD always lit.

```ember
fn draw_tile_lit(state: i64) {
    if (state == 2) { light(100); }        // a lit tile
    else if (state == 1) { light(60); }    // a half-lit tile
    else { light(-1); }                    // dark: follow the backlight
}
// in tick(): backlight(30); light(-1); cls(0);  ...draw tiles with draw_tile_lit...
//            light(100); draw_wick(); draw_hud();   // always lit, even at night
```

### Palette

A game can choose its own 16 colours. `palette(text)` is called once at start-up, next to the `sprite` calls, and
every pixel the game has drawn or will draw is shown in them. The pixels themselves are still the numbers 0 to 15:
`pget`, `pal`, the frame hash and the saves are the same with any palette.

The text is 16 colours separated by spaces, tabs or new lines. Each is `RRGGBB` (a `#` in front is allowed), then
optionally `*0` to `*6` for **glow**, then optionally `:NAME`. At most 1,024 bytes. `palette("default")` is the
console palette.

- **Glow.** The look's halo (bloom) used to belong to slots 9 to 14, whatever colour they held. Now the game says
  which of its colours are lights: `ffb53d*5` marks a lamp. `*1` glows as EMBER used to, `*4` as AMBER and `*6` as
  SPARK; no mark means no glow. A green lamp glows green. In the console palette those six slots carry `*1` to
  `*6`, so existing games look exactly as before.
- **Names** (a capital letter, then up to 9 capitals, digits or `_`) are for you and the tools; the console skips them.
- **Bad text changes nothing.** It returns 0 and writes one line to the Log, for example `palette: 15 colours, want 16`,
  `palette: colour 5 'ffb53': want 6 hex digits` (slots count from 0), `palette: colour 13 'ffb53d*9': glow is *0 to *6`,
  `palette: colour 13: name is up to 10 of A-Z 0-9 _` or `palette: text too large (max 1024 bytes)`. The colours on
  screen stay as they were. The console does not judge taste: check by eye that every colour can be read on the others.
- **While the game runs.** `palette_fade(text, t)` shows a mix: `t` 0 is the colours of your last `palette` call, 256
  is `text`, and anything between is mixed per channel (`(base * (256 - t) + target * t + 128) >> 8`, glow too). The
  base never moves, so a fade does not drift: call it every tick with the new `t`. `palette_set(i, rgb)` shows one
  colour in one slot until the next `palette` or `palette_fade`, for a pulse or a shimmer. None of the three draws a
  pixel. They cost `len / 8` work units, like `sprite`.
- **One set of colours per shown frame.** The last call in a tick wins. The change moves every pixel of a slot, HUD
  text included, so a game that draws its sky and its text in one slot cannot darken one of them. `backlight` stays
  the plain dimmer and `light` the tool for a lit area in a dark room.
- **When the colours reset.** A launch, Restart, a cart switch, a return to the launcher and a recovery after a crash
  all start in the console palette, then `@entry` sets the game's own. A hot swap keeps the colours and then runs
  `@on_reload` (call your `palette` there too); if the new source no longer calls `palette`, `palette_fade` or
  `palette_set`, the console palette comes back. A trap freezes the colours with the picture. Saves are never touched:
  a game that offers a choice of colour schemes saves its own number.
- **Calm.** With Calm on, the screen moves each shown colour at most 16 of 255 per frame, so a palette change is a
  16-frame fade and cannot flash. A launch, Restart or reboot never fades in from the previous colours. With Calm off a game
  may cut hard, as it can with `cls`. A palette change costs one draw, like any other change of the picture.
  Calm also limits flashing in the picture itself, in two ways. The brightness limiter lets the mean light of the screen
  rise by at most 1.5% a frame. The colour guard looks at the mean colour of every 8 by 8 block: when the colour of at
  least one eighth of the screen reverses or comes back to a colour it had a few changes ago (a red screen, then a green
  one, then red again; or a cycle through three, six or sixteen colours), it lets that happen at most
  6 times in any second (3 flashes), and a reversal to or from a saturated red at most 4 times. A picture that would be
  one reversal too many is not shown: the screen keeps the last allowed picture, so a game that strobes red and green
  every frame shows a few changes and then holds still. A game that changes colour a few times a second, fades, scrolls
  or dithers looks the same with Calm on. What Calm does not cover: a flash on a small part of the screen (under one
  eighth), a fast change of fine detail with the same mean colour, a palette that a game swings back and forth
  faster than the 16-frame fade (the fade limits each step, not the swing; the guard only looks at pictures that
  change), and games on a display that is not the console's own
  (the guard works on the 160 x 144 picture, not on what the monitor or a capture card does with it). It is a limit, not
  a medical guarantee; a game should not strobe the screen in the first place.
- **The launcher, the icons and the Market stay in the console palette.** An `icon.bmp` is drawn in it.
- **Shared screens.** The scoreboard overlay and other panels that use fixed slot numbers call `palette_ui(slot)` for
  every colour. It returns `slot` unchanged in the console palette. In any other palette it maps slot 0 to the darkest
  colour, slots 1 and 2 to the colour nearest the console's that has 7:1 contrast with the lightest, and every other slot
  to the nearest colour that has 5:1 contrast on all three, or else to the lightest colour. A palette needs one dark and
  one light colour with 7:1 contrast between them for the shared screens to read: a palette of pale colours only (every
  colour within about 1.5:1 of the others) has no readable pair, and the shared scoreboard is then faint.
- **The editor shows your colours.** While a game shows colours of its own, the sprite and tilemap editors, the Docs'
  Palette widget and the colour chips show those colours, and label them with the names from your palette text
  (`34503a:MOSS`) or the hex when it has none. The Publish page shows an icon as the launcher draws it, in console colours.
- **Old carts.** A cart that has its own `fn palette`, `fn palette_fade`, `fn palette_set`, `fn palette_ui` or `fn stick`
  (written before these natives existed) still compiles and calls its own function: the console drops those five
  natives for such a cart. Natives from the first release (`light`, `text`, ...) are not replaced that way; a function with
  one of their names fails to compile, as before. A cart that calls `palette` needs a console with it, so a Market cart
  that does sets `min_runtime_version` to 1.3.0.

A worked example: the block game's palette, CAIRNLIGHT. It keeps the console's greys, trades STEEL for a dark moss
and SPARK for a light lichen, turns BLAZE into timber brown and GLOW into sand, and marks AMBER (slot 12) as the only
light. Put it in a function so `@entry` and `@on_reload` both call it.

```ember
fn load_colours() {
    palette(r"""
        0b0e14:VOID    151b27:NIGHT   212a3a:DUSK    35425a:SLATE
        34503a:MOSS    687891:FOG     a5b2c4:MIST    dde5ee:FROST
        3e1316:CINDER  8e1d19*1:EMBER d4401c*2:FLAME 85552f:TIMBER
        ffb53d*5:AMBER efd08c:SAND    83995e:LICHEN  4b9bc9:TIDE
    """);
}
// @entry fn boot() -> i64 { load_colours(); return 1; }     @on_reload fn reloaded() { load_colours(); }
```

Day and night is one call per tick, `t` from 0 (the colours above) to 256 (the colours below):

```ember
fn dusk_colours(t: i64) {
    palette_fade(r"""
        04060d 0a1020 121a30 1c2640 2a3550 485a78 8090b0 b8c4dc
        1a0b10 4a1210 8a2a14 b05010 e09020*4 f0d080*5 fff0d0*6 1f4a80
    """, t);
}
```

`console/tests/fixtures/palette_probe.ember` is a small cart that sets CAIRNLIGHT, fades to a second palette over 256
ticks, pulses one slot with `palette_set` and goes back to the console palette with `palette("default")`.

### Text

| Signature | What it does |
|---|---|
| `cursor(x: i64, y: i64)` | move the text cursor; the x is also where `\n` returns to |
| `textscale(s: i64)` | text scale 1..4 |
| `text(s: u8[]) -> i64` | draw a string literal at the cursor in the pen colour; returns the new cursor x |
| `textw(s: u8[]) -> i64` | pixel width of the string at the current scale (widest line, no trailing gap); 0 if empty |
| `num(v: i64) -> i64` | draw a decimal number at the cursor (`-` for negatives); returns the new cursor x |
| `numz(v: i64, digits: i64) -> i64` | like `num`, zero-padded to `digits` (1..19) |

### Input

| Signature | What it does |
|---|---|
| `btn(b: i64) -> bool` | is button `b` held this tick? |
| `btnp(b: i64) -> bool` | was button `b` pressed this tick (and not held on the previous tick)? |
| `stick(n: i64, axis: i64) -> i64` | analog stick `n` (0 left, 1 right), axis 0 X (right is positive) or 1 Y (down is positive): -127..127, 0 inside the deadzone |

A button number outside 0..13 is simply false, and so is any button the device does not have. `stick` returns 0
for any other `n` or `axis`, and on a device without that stick. Buttons and sticks are latched at the start of the tick.

```ember
global px: i64 = 80;
@on_tick
fn tick() {
    px = px + stick(0, 0) / 32;     // left stick X: up to 3 pixels a tick
    if (btn(8)) { px = 80; }        // X recentres
    cls(1); color(7); rect(px, 70, 4, 4);
}
```

### Sound

| Signature | What it does |
|---|---|
| `voice(wave: i64, vol: i64)` | choose the voice for later notes: wave 0..4, volume 0..15 (default 0, 8). Wave + 8 is the same wave as a soft tone: it swells and fades, up to 10 seconds (section 7) |
| `tone(f0: i64, f1: i64, ms: i64)` | play a note that slides from `f0` Hz to `f1` Hz over `ms` milliseconds |
| `beep(f: i64, ms: i64)` | a steady note: `tone(f, f, ms)` |
| `music(tune: u8[]) -> i64` | play a tune text (a header line, up to five lanes — `lead`/`bass`/`arp`/`drums`/`pad` — of 16 steps per bar, optional `filter`/`fallback`/`reverb`/`send`/`glue`/`duck`, and a `chords` line); returns 1 when it now plays, 0 when rejected (one `music:` line in the Log, and the prior music plays on). Same tune name keeps its place; another starts at step 0 |
| `music_stop()` | stop the music and forget the tune and any duck; the next `music` starts at step 0 |
| `music_pause(on: i64)` | nonzero freezes the music in place, 0 resumes it; does nothing while no tune plays |
| `music_volume(v: i64)` | music loudness 0..15 (15 is full, 0 is silent); your own `tone` and `beep` calls are not touched |
| `music_duck(ms: i64)` | the arpeggio and drums rest for `ms` milliseconds (0..10000), so an effect has voices to spare; lead and bass play on. Does nothing while no tune plays or the tune is paused |
| `music_pos() -> i64` | the step the music played last (0 up to bars x 16 - 1), or -1 when no music plays |
| `music_lane(lane: i64, vol: i64)` | scale or mute lane `0..4` (`lead`/`bass`/`arp`/`drums`/`pad`, `-1` for all) to volume `0..15` (`-1` resets to 15) without touching your effects |
| `music_filter(lane: i64, cut: i64, res: i64)` | move the filter of lane `0..2` (`lead`/`bass`/`arp`, `-1` for all) to cutoff `20..20000` Hz and resonance `0..15`; `(lane, 0, 0)` turns it off and a negative `cut` gives the lane back to the tune's own `filter` line. See [Dynamic Audio & Music](10-dynamic-audio.md) |
| `music_tempo(tps: i64)` | override ticks per step (`2..30`) dynamically at runtime; `0` restores the active section's default tempo |
| `music_transpose(semi: i64, mode: i64)` | shift key signature live by `-24..24` semitones and optionally remap scale degrees to `mode` `0..7` (`-1` keeps the tune's mode) |
| `music_vary(lane: i64, every: i64, for_bars: i64, mode_seed: i64)` | override variation on lane `0..3` at runtime (`every` `0` turns off, `-1` clears override; `mode_seed` `0..4` or `((seed+1)<<3)\|mode`) |
| `music_section(name: u8[], quantized: i64) -> i64` | switch to `"main"` or a named `section` (`""` resumes `order`); `quantized != 0` switches on the next bar boundary, `0` preserves beat phase immediately |
| `music_queue(tune: u8[]) -> i64` | parse a tune text and seamlessly swap to it on the next bar boundary (`1` queued, `0` rejected) |
| `music_cue(tune: u8[], quantized: i64) -> i64` | play a one-shot stinger tune once (immediately or on next bar) and cleanly resume the underlying tune afterward |

### Scoreboard

Global online high scores for market-synced carts (see [Cart Market & Signing Guide](12-cart-market.md)). Offline or while editing locally, `lb_available()` returns `0` and all calls safely no-op.

| Signature | What it does |
|---|---|
| `lb_available() -> i64` | `1` when running an unmodified market-synced cart online, else `0` |
| `lb_status() -> i64` | request status: `0` idle, `1` loading, `2` ready, `3` error |
| `lb_board(name: u8[]) -> i64` | select active board (`1..16` chars `[a-z0-9_-]`, default `"main"`); `// @board main time "BEST TIME"` at the top of the game makes it a board of times, or gives it a name ([Cart Market](12-cart-market.md), section 8) |
| `lb_fetch(board: u8[]) -> i64` | fetch top entries (core holds up to 50) for `board` (`""` keeps current board); `1` queued, `0` busy/offline |
| `lb_submit(tag: u8[], score: i64) -> i64` | submit `score` with `3..8` char tag (`[A-Z0-9_-]`); `1` queued, `0` rejected |
| `lb_count() -> i64` | number of loaded entries (`0..50`) |
| `lb_rank(idx: i64) -> i64` | 1-based rank of entry `idx` (`0` out of range) |
| `lb_score(idx: i64) -> i64` | score of entry `idx` (`0` out of range) |
| `lb_draw_name(idx: i64, x: i64, y: i64) -> i64` | draw entry `idx`'s player tag at `(x, y)` |
| `lb_name_char(idx: i64, pos: i64) -> i64` | ASCII code of character `pos` in entry `idx`'s tag (`0` out of range) |
| `lb_my_rank() -> i64` | 1-based rank from your last `lb_submit()` (`0` if none) |

```ember
if (lb_available() != 0 && lb_status() == 2) {
    let mut i: i64 = 0;
    while (i < lb_count() && i < 5) {
        let top: i64 = lb_score(i);
        lb_draw_name(i, 12, 24 + i * 10);
        i += 1;
    }
}
```

**One submit per finished run.** The shipped games share one overlay (`scoreboard.ember`, copied byte for byte into each cart; a cart that calls `palette(`, `palette_fade(` or `palette_set(` carries overlay v3 instead, `console/shared/scoreboard_v3.ember`, which draws every colour through `palette_ui` and shows the selected initial dark on light; a game that draws its own values, a time or a ladder, carries the copy that `console/shared/scoreboard_own.cjs` makes of v3 and says with `LB_LOW` whether the lowest value is the best one). It keeps a per-run latch: the cart calls `lb_ui_run_begin()` where a run starts, and `lb_ui_run_end(score, board)` once where the run ends. A score is posted only from the initials entry on the run-end screen, never during play, and a queued post closes the latch so the same run cannot post twice. A failed post (`lb_status()` is `3`) opens the latch again so A can send it once more. When a lower score than the player's own best was sent, the banner reads `YOUR BEST STAYS <best>` instead of `POSTED! RANK #n` (the server keeps the better score per tag; the overlay finds it in the entry that holds `lb_my_rank()`, so it works with any server answer; a player outside the returned list sees `SUBMITTED!`). The board shows only while `lb_available() != 0`, so offline a cart plays as before, with one exception: Warmlings' Cuddle Time beat now shows `SCORE` counting up where it showed `MOVES LEFT`, online and offline. A cart whose board is not open yet shows no scoreboard hint on its title. Its draw function resets the camera, text scale, palette, light and depth mode first, and puts the ambient light back at the end.

### Blocks

**Final.** The `vox_*` natives, `at`, `far`, `thing_*` and the saving calls are final: their numbers, arguments and results stay as they are, so a game written against them runs on every later console. A game that needs one of the newer words says which console it needs in its header (`// @cart.min_runtime_version: 10300` for console 1.3.0, the one that has `@wake` and the list of stored worlds); a console of version 1.3.0 or newer that is older than the game says so ("this game needs Ember Pocket X.Y.Z or newer") instead of failing on an unknown word; a console older than 1.3.0 does not know the header and shows the compile error for the unknown word.

A 3D view of a world made of blocks, drawn by the console itself (160 x 72 rays, each two screen rows). The console holds the world, so a cart never copies it: you build it with `vox_set`, `vox_box` and `vox_ball`, describe how each kind of block looks, point the camera, and call `vox_draw` once a tick. Positions and sizes are in 1/256 block, angles are 4,096 to a full turn, and `y` is up. A **cell** is one number, `x | y << 8 | z << 16`, each part 0 to 255.

| Signature | What it does |
|---|---|
| `vox_new(sx: i64, sy: i64, sz: i64) -> i64` | make an empty world and drop the old one: `sx` and `sz` 16..256, `sy` 16..64, at most 4,194,304 cells (256 x 64 x 256, kept whole in memory). Returns the cell count, or 0 (one log line) when the size is refused and the old world stays |
| `vox_get(x: i64, y: i64, z: i64) -> i64` | the block at a cell: 0 for air, 0 above the world, and -1 beside or below it, so a cart can treat the edge as solid |
| `vox_set(x: i64, y: i64, z: i64, id: i64) -> i64` | put block `id` (0 to 127) there; returns the old block, or -1 when nothing was written |
| `vox_box(a: i64, b: i64, id: i64, over: i64) -> i64` | fill the box between cells `a` and `b`, both included. `over` -1 fills everything, 0..127 replaces only that block. Returns the cells changed |
| `vox_ball(c: i64, r: i64, id: i64, over: i64) -> i64` | the same for a ball around cell `c` with radius `r` in quarter blocks (0 to 64), clipped to the world |
| `vox_tex(art: u8[], t: i64) -> i64` | texture `t` (0 to 159): exactly 8 x 8, in the `sprite()` text format; `.` is a hole. Returns 1, or 0 with one log line |
| `vox_block(id: i64, side: i64, top: i64, flags: i64)` | how block `id` (1 to 127) looks: the texture of its four sides, of its top (the bottom uses the side texture), and flags. 128 to 255 describe a picture for `vox_icon` alone: no cell takes such a number |
| `vox_cam(x: i64, y: i64, z: i64)` | the eye, kept inside the world |
| `vox_look(yaw: i64, pitch: i64, dist: i64, flags: i64)` | where it looks: yaw 0 looks along +z and 1,024 along +x; pitch -1,000 to 1,000, positive looks up; view distance 4 to 32 blocks (when a shader draws the world, `vox_spr` shows sprites out to what you ask, up to 128); flag 1 turns on the far hills; flags 16 and 32 together are the field of view: 0 normal (70 degrees), 16 narrow (55), 32 wide (85) |
| `vox_sky(high: i64, low: i64, night: i64, lamp: i64)` | the sky colour overhead, the colour at the horizon (also the fog), the night, 0 (day) to 15 (deepest), and the radius of the light you carry |
| `vox_mark(cell: i64, crack: i64, c: i64)` | outline one cell in colour `c` and draw cracks at stage 0 to 8 on it; cell -1 clears the mark |
| `vox_draw() -> i64` | draw the view over the whole screen. Returns 1, or 0 when there is no world |
| `vox_pick(reach: i64) -> i64` | what the crosshair points at within `reach`: `cell + (face << 24)`, or -1. Faces: 0 -x, 1 +x, 2 bottom, 3 top, 4 -z, 5 +z |
| `vox_at(x: i64, y: i64, z: i64)` | where the next `vox_spr` stands (the middle of its feet) |
| `vox_spr(id: i64, w: i64, h: i64, flags: i64) -> i64` | an upright picture in the world, hidden by nearer blocks. `id` 0..63 is a sprite you made with `sprite()`, 64..223 is texture `id - 64`. Returns the screen pixels drawn, 0 when hidden |
| `vox_model(m: i64, lo: i64, hi: i64, tex: i64)` | adds a box to model `m` (0 to 7, up to 16 boxes each; more are ignored). `lo` and `hi` are two corners in sixteenths of a block from the model's foot, `x \| y << 8 \| z << 16` with 128 added to each part (so -128 to 127). `tex`: the side picture (a texture number 0 to 159) `\| top << 8`, plus 65,536 for a box that glows. Both corners negative forget the model. A new cart starts with no boxes |
| `vox_body(m: i64, turn: i64, light: i64) -> i64` | draws model `m` at the place `vox_at` gave, turned by `turn` = yaw + 65,536 * pitch + 4,294,967,296 * roll (4,096 to a turn, the same way as `vox_look`'s yaw; the model's front is its +z). `light` 0 to 100 is the level of a face that looks up, the other faces are dimmer by their direction. Returns the screen pixels drawn; 0 before `vox_draw` or `vox_view` in the tick and for a body more than 64 blocks away |
| `vox_icon(id: i64, x: i64, y: i64, flags: i64)` | block `id` as an 8 x 8 icon at screen `x`, `y` (flag 1 draws it 16 x 16): for a hotbar. Also the numbers 128 to 255, which are no blocks: `vox_block` gives them a picture, and only this native draws them, so the things of a satchel need no block numbers |

**Block flags** (`vox_block`, add them up): 1 liquid (opaque from outside, invisible while the eye is inside it, and `vox_pick` passes through it); 2 glowing (never shaded, and lit at level 100 when the cart uses `light()`); 4 holes (a ray passes through `.` pixels: leaves, glass, grates; without it a `.` draws as the texture's main colour); 8 not a target (`vox_pick` passes through it); 16 to 128 how far the block lights its surroundings, 0 to 15 (add `emit * 16`: a lamp, a fire; the light spreads one step less each block and every block stops it); 256 to 8,192 the shape, a number 0 to 63 times 256 (0 a cube; **256 a cross**: in its cell stand two flat upright planes from corner to corner, each showing the block's side picture, a `.` pixel of it lets the ray through, and both sides of a plane show it; nothing is on the top and the bottom, so from straight above one sees the thin cross at most. A cross is for plants, grass and reeds: it casts no hard shadow, gives no corner shade, `vox_pick` aims at the middle part of its cell (0.2 to 0.8 across, the whole height), and light goes through it like air (sky light and lamp light; its cell holds the light that is there, and the faces beside, above and under it, and the plant itself, are lit by what they find), so a plant never darkens the ground it stands on, nor a plant stacked on another. Within 9 blocks it shows its picture; beyond that it is the box round the pixels of its picture, solid, in the picture's main colour (in a shader, `vox_skin` keeps its leaves over its root). **512 a cube of loose stuff** (turf, loam, sand, snow: it looks like a cube; in a shader, `vox_skin` shifts its picture from block to block and keeps the shares of its colours at every distance; add 4 as well for leaves). The numbers 4 to 20 are the shapes of boxes described under "Blocks that are not cubes" below; other numbers draw as cubes, some of them with a look of their own); 65,536 to 983,040 how fast a sliding picture goes (shapes 36 to 43: ticks a texel, 1 to 15, times 65,536; nothing: 12).

##### Blocks that are not cubes

A block can stand in its cell as one or two boxes: a half block, stairs, a thin panel (a door, a shutter), a post. The shape is the number in bits 8 to 13 of the flags (the number times 256). One table in the console holds the boxes, in sixteenths of a block, and every part reads it: the picture, `vox_pick`, bodies, the light, the sun and `vox_path`.

| Number | Shape | Boxes (x, y, z, 0 to 16) | Light | Shadow of the sun |
|---|---|---|---|---|
| 4 | half block, low | 0 0 0 to 16 8 16 | stops it from below | a whole block's |
| 5 | half block, high | 0 8 0 to 16 16 16 | stops it from above | a whole block's |
| 8 to 11 | stairs, rising to side 0 to 3 | the low half, and the upper half on side q | stops it from below and on side q | a whole block's |
| 12 to 15 | thin panel on side 0 to 3 (a closed door, a shut shutter) | 2 thick, the whole height, on side q | stops it on side q | a whole block's |
| 16 to 19 | the same boxes that let the sun pass (an open door, a ladder) | as the panel | stops it on side q | none |
| 20 | post | 5 0 5 to 11 16 11 | | none |

A side q counts the way the look turns: 0 is +z, 1 is +x, 2 is -z and 3 is -x, so the side one looks at is `((yaw + 512) / 1,024) & 3` with the yaw of `vox_look`, and a quarter turn to the right is one more. Some of the numbers that are cubes carry a look instead of a shape (the block stays a whole cube for the picture, the light, `vox_pick` and the walk):

| Number | Look |
|---|---|
| 32 | the look "glows by texel": a cart's own shader reads it (`vox_kind(h) & 128`) and shows the texels of its glowing colours at full strength, the rest lit like any block (veins in stone, lit windows, slag under a crust); `vox_draw` without a graphics chip shows the whole block at full light |
| 33 | clear glass: light, lamps and the sun go through it, and a shader sees what lies behind (`vox_behind` in the shader guide); `vox_draw` draws it as a block with holes |
| 34 | ice: light goes through as for 33; a shader's look ends at its face |
| 36 to 39 | the picture on the top face slides toward side 0 to 3, wrapping round the block: one texel in 12 ticks, or as fast as you say: add `n * 65536` to the flags for one texel in `n` ticks (1 to 15; 8 texels are a block, so 3 is two and a half blocks a second); with `vox_skin` it moves the same way at every distance. `vox_draw` without a graphics chip shows the picture at rest, so draw which way it goes, too |
| 40 to 43 | the same, and the glowing texels as for 32: molten stuff. `vox_skin` treats it as loose stuff (it has no lines to keep), so it flows at every distance |

Every other number is a cube, and a liquid with a shape is a cube. A block with a shape gives no light of its own (the emit bits are ignored, as for a cross).

![a house in Cairnlight: steps up to an open door, the door from close by, a ladder on a wall, and a stair with the mark round its two boxes](img/block_shapes.png)

- **The picture.** The engine's walk (`vox_see`, drawn by the console before your colours) stops at a cell with such a shape as at a cube. A second pass, drawn only while such a cell is in view, tests the boxes and lets the ray go on cell by cell when it misses them; your `@shader` needs no change and sees the exact place and side. A shader's own `walk(vox, ...)` and `vox_clear` take the block as a whole block. A ray that leaves a box walks on in whole cells: a computed restart point would leave holes in a wall. `vox_draw` (no chip) and `vox_pick` read the same table, and a pick names the block and the face of the box: the top of a low half block is the top face of its own cell. On the web page the second pass is there too; in an endless world only the processor draws the shapes today, the chip shows cubes.
- **Light.** Light goes through the cell of a shaped block but not over a side its boxes close wholly (the table above): a roof of half blocks is dark below and bright above, a shut door keeps the day out, an open one lets it in. The map of the sun takes whole blocks; a face inside its cell is lit as the face of the whole block would be.
- **Bodies.** `body_step` walks up exactly as high as what stands there, at most one block: half a block up onto a half block, a stair at a time, with no jump. A body that is inside a box (a door that opened onto it) is never held. `vox_path` treats an open door and a ladder as free cells, and a low half block or a stair as a place inside its own cell.
- **Cost.** A world without such blocks costs nothing; a village of 470 of them filling the picture costs about 1.6 ms a picture on the handheld (the 60 pictures a second of the whole game held).


**How it is shaded.** The console lights the world itself and repairs the light round each change. Every air cell has a sky light (0 to 7: it falls straight down without loss and loses one step sideways, so caves and roofs are dark) and a lamp light (0 to 15, from blocks with an emit number, losing one a step). A face is shaded by the light of the air in front of it, blended with its neighbours so corners are soft, and by its direction (tops lightest, undersides darkest). `night` scales the sky's share down by `(15 - night) / 15`; lamps do not change. The light you carry (`lamp` of `vox_sky`) lights a face less the farther it is from the eye, up to 1.5 times that radius. Only fire, lamps and emberstone should glow. A colour darkens along its own ramp: the greys down to VOID, the fires through CINDER to VOID, TIDE to STEEL. A texture whose main colour is VOID or NIGHT turns black in shade, so use colours 2 to 7 or 10 to 15 for the main colour. The last quarter of the view distance fades into the horizon colour in a dither. Textures show within 8 blocks; past that a block draws in its texture's most common colour, which stops far texture from shimmering. A block with no texture draws in MIST, so a mistake is visible. With flag 1 of `vox_look` the hills beyond the view distance (out to 56 blocks) show as a silhouette in the `high` sky colour.

A frame, in the order a cart calls it:

```ember
let eye_x: i64 = 40 * 256 + 128;
let eye_z: i64 = 44 * 256 + 128;
vox_cam(eye_x, 12 * 256, eye_z);
vox_look(1024, 0, 16, 1);
let hit: i64 = vox_pick(5 * 256);        // this frame's camera, so the outline never lags
if (hit >= 0) { vox_mark(hit & 0xffffff, 0, 7); } else { vox_mark(0 - 1, 0, 7); }
vox_sky(6, 7, 0, 6 * 256);
vox_draw();
vox_at(41 * 256, 8 * 256, 44 * 256);
vox_spr(3, 128, 128, 0);                 // a creature: hidden by blocks in front of it
vox_icon(1, 4, 132, 0);
```

Build the world once in `@entry` (or over several ticks, a few rows each: the first call may use 10,000,000 units, a tick 2,000,000):

```ember
@entry
fn boot() -> i64 {
    vox_new(64, 32, 64);
    vox_tex(r"""
        66666665
        66666665
        66666665
        55555555
        66656666
        66656666
        66656666
        55555555
    """, 0);
    vox_block(1, 0, 0, 0);               // block 1: texture 0 on the sides and on top
    vox_box(0, 63 | (3 << 8) | (63 << 16), 1, 0 - 1);   // a floor four blocks thick
    return 1;
}
```

**What `vox_draw` follows and ignores.** It follows `pal()` and the light plane, and ignores `camera()` and `zmode()` and does not write the depth buffer. It fills all 160 x 144 pixels; draw the HUD afterwards with `rect`, `text`, `spr` and `vox_icon`. `vox_spr` and `vox_pick` work from the camera as it is, and `vox_spr` draws nothing before `vox_draw` in the same tick. Sprites do not hide each other: draw far ones first. Flag 4 of `vox_spr` draws only where the view shows sky (the sun, the moon, smoke above a tower: it works beyond the view distance); flag 1 mirrors; flag 2 draws at full brightness.

**Bodies of boxes.** A boat, a cart, a sled: make the model once with `vox_model` (a box a call, in sixteenths, so a thin plank is 2 wide), then each tick `vox_at(x, y, z)` and `vox_body(m, turn, light)`. The console works out, for every pixel the body covers, which box is nearest and how far away it is, and hands each pixel to the picture with its own distance: land in front of the body hides it exactly where the land is nearer, also where a bank cuts through the middle of it, and the same pixels come out whether the console or a graphics chip draws the world. A box is cut where it passes the eye's plane, so a body one sits in or passes close by is drawn right. The call costs `24 + 8 x boxes + rows of the boxes on the screen + pixels looked at + pixels drawn` units, plus a sixteenth of the rectangle round the boxes (boxes that end up beside the screen still pay for their rows): a boat across a third of the screen is about 4,000, one far off a few hundred, and four boats in view stay under 20,000 of the 1,000,000 a tick.

![a boat of twelve boxes on the water seen from a few blocks off, and the same boat seen from inside it, beached with the bow at a bank](img/vox_body.png)



```ember
fn plank(x0: i64, y0: i64, z0: i64, x1: i64, y1: i64, z1: i64, tex: i64) {
    vox_model(0, (x0 + 128) | ((y0 + 128) << 8) | ((z0 + 128) << 16), (x1 + 128) | ((y1 + 128) << 8) | ((z1 + 128) << 16), tex | (tex << 8));
}
// once: plank(-8, 0, -16, 8, 2, 16, 3);  plank(-10, 1, -16, -8, 8, 16, 3);  plank(8, 1, -16, 10, 8, 16, 3);
// each tick, after vox_draw or vox_view:
//   vox_at(bx, by, bz);  vox_body(0, heading, 100);
```

**Cost.** A `vox_draw` charges `(pixels >> 4) + rays + (steps >> 1) + (hits >> 3)` units plus the light work still owed: about 60,000 to 150,000 for a full frame, so draw once a tick. `vox_new` charges `cells >> 6`, `vox_box` and `vox_ball` about one unit per column and one per 16 cells, `vox_set` one, `vox_pick` one plus its steps, `vox_spr` one plus one per column and one per 2 pixels (it was one per 16), and a change to the liquid flag of a block one plus one per 8 cells scanned. A `vox_set` that changes the light charges one plus two per cell the light visited. Every machine draws the same pixels.

**Bad arguments never trap.** Numbers clamp where the table says so; a bad id, cell or texture does nothing and returns the "nothing" value, and the first misuse of each native writes one log line. The world, textures, block looks and camera survive a hot swap (so edited art shows at once: register textures and blocks in `@on_reload` too), but `vox_new` belongs in `@entry` (or in the cart's own loading, never in `@on_reload`), because calling it on reload would erase the world. A reset, a cold start or switching cart frees the world.

#### Bodies, light, saving and pads

These natives (107 to 124) make a game that moves like a game and stays when you leave. All use the world of the blocks above.

| Signature | What it does |
|---|---|
| `body_set(i: i64, x: i64, y: i64, z: i64)` | put body `i` (0..47) at a place in 1/256 block, `y` its feet, `x` and `z` its middle; at rest |
| `body_size(i: i64, w: i64, h: i64, flags: i64)` | its width and height in 1/256 block (1 to 1,024 and 1 to 2,048); flags 1 steps up one block, 2 careful (never walks off an edge it stands on), 4 floats (rises to the surface), 8 no weight, 16 curtain (walks through leaves), 32 running liquid carries it along (`vox_flow`) |
| `body_vel(i: i64, vx: i64, vy: i64, vz: i64)` | its speed in 1/4,096 block a tick (clamped to 4,095) |
| `body_step(i: i64) -> i64` | one tick: weight (64 a tick, at most 2,032; in water 16 and 224), then x, z and y one axis at a time against the cells; it never ends inside a block or outside the world. Returns bits: 1 on ground, 2 hit x, 4 hit z, 8 hit head, 16 feet in water, 32 eyes in water, 64 stepped up, and from bit 8 the quarter blocks fallen when it landed (0 landing in water). A jump speed of 848 rises 1.27 blocks. Charges 24 |
| `body_get(i: i64, what: i64) -> i64` | 0..2 place (1/256), 3..5 speed, 6 the block underfoot, 7 on ground |
| `vox_light(x: i64, y: i64, z: i64) -> i64` | the light of an air cell: lamp in bits 0..3, sky in bits 4..6; 0 for a block, -1 outside the world |
| `vox_sun(x: i64, y: i64, z: i64) -> i64` | the sun map (see GPU shaders, 5i): the direction TOWARD the light in thousandths (a vector of any length, y up); call it every tick. Returns 1 once a map of that direction is ready, 0 before. A shader then asks `vox_sunlit(h)` for the share of light a hit gets (0 shadow to 1 lit, soft edges). Keep the direction steady: a jump of more than 3 degrees starts a new map |
| `vox_relight() -> i64` | work off light owed after `vox_new`, `vox_box` or `vox_ball` (at most 100,000 units a call); 1 when everything is lit. `vox_draw` does it too, a slice at a time: loop this on a loading screen |
| `vox_base()` | start recording what changes in the world from now (one bit a cell, a dirty flag a 16 x 16 chunk); call it once the world is built |
| `vox_tidy() -> i64` | pack one changed chunk (5,000 units); returns how many are left. Call it every few ticks so a save is quick |
| `vox_pack(dst: u8[], at: i64) -> i64` | write every change since `vox_base` into `dst` from byte `at`; returns the end, or minus the end that would be needed if `dst` is too small, or -(2^40) if more than 24 chunks are still untidy (call `vox_tidy`, then again) |
| `vox_unpack(src: u8[], at: i64) -> i64` | read what `vox_pack` wrote; everything is checked first, so a bad buffer changes nothing and returns -1; returns the end |
| `vox_path(cell: i64, r: i64) -> i64` | build a walk field toward a cell: breadth first over places a body can stand, up 1 and down 3, out to `r` (1..24) blocks; bits 8..11 of `r` make cells lit above that lamp light count as walls (creatures that shun light). Returns the places reached. Charges nodes * 4 + probes |
| `vox_toward(x: i64, y: i64, z: i64) -> i64` | the next cell (`x \| y << 8 \| z << 16`) to step to from a cell, or -1 |
| `blob_save(data: u8[], arg: i64) -> i64` | hand bytes to the host to keep: `arg` is the slot (0..15) plus 16 times the length (at most 131,072). Returns the save number, 0 if refused. A length of 0 empties the slot, so `blob_save(data, slot)` without the length is a slot emptied, not a save (the log says so once). In an endless world the changed regions are made safe first (see "A save is one moment"). Charges one per 8 bytes |
| `blob_load(dst: u8[], slot: i64) -> i64` | the stored bytes: the length, 0 for none, minus the length if `dst` is too small. Like `load` it works from the first line of `@entry` on: the console hands the stored saves over before the game starts |
| `blob_info(slot: i64, what: i64) -> i64` | 0 state (0 none, 1 writing, 2 stored, 3 failed, 4 damaged), 1 length, 2 which save |
| `pad_caps() -> i64` | what the player holds, from the first frame: bit 0 left stick, 1 right stick, 2 X and Y, 3 shoulders, 4 triggers, 5 a D-pad of its own, 6 stick clicks, 7 keyboard, 8 mouse, 9 touch |
| `leaving() -> i64` | 1 while the console waits for the cart to save before closing it (the menu chord, a closed window or a hidden tab): save at once. The host runs up to 30 more ticks and stops when a save has gone through. See "Saving when the game is closed" below for who is asked |
| `gpu() -> i64` | 0 when the console itself draws `@shader` functions (headless, no WebGL2, a shader that did not build, a lost context), 1 when a graphics chip does, 2 when it does but the block world is still being sent (to all three copies the chip keeps: the first start sends it three times, and 2 lasts until the third is complete, so the loading picture covers all of it and no picture of the first seconds of play carries that load). A game with its own CPU picture (`vox_draw`) asks this every tick; see the GPU shaders page |
| `away(d: i64)` | what is drawn next stands `d` away (1/256 block, like `vox_at`): where a shader drew land nearer (it said so with `deep`), the new pixels are hidden. `away(-1)` ends it. Draws that follow with no `away` clear it again |
| `vox_view() -> i64` | for a world a shader draws: the camera of this tick is known, so `vox_spr` and `vox_pick` work without `vox_draw`. 1 when there is a world |
| `at(x: i64, y: i64, z: i64) -> i64` | a place for `vox_box`, `vox_ball`, `vox_mark` and `vox_path`: x and z 28 bits each (-134,217,728 to 134,217,727), y 0 to 126. In a world from `vox_new` with all three in 0..255 it is the old number `x + y * 256 + z * 65,536`, so an old cart's saves and pictures do not change; in an endless world it is always a wide place. It looks at the world that exists when it is called, so call it after `vox_new` or `vox_endless` |
| `vox_endless(seed: i64) -> i64` | an endless world instead of `vox_new`: see below. Call it in `@entry` or later, never in `@on_reload` (the world would be erased) Returns 1, or 0 when refused |
| `vox_ready() -> i64` | in an endless world: how many blocks around the camera have their cells made (up to about 128), 0 while light is owed and in a world from `vox_new`; the light of the last 14 of them can still gain from a piece to come |
| `vox_face() -> i64` | the face the last `vox_pick` found: 0 -x, 1 +x, 2 bottom, 3 top, 4 -z, 5 +z, as in `vox_pick` of a world from `vox_new` (the one way to read it in an endless world, where `vox_pick` returns a wide place) |
| `far(h: i64, block: i64) -> i64` | what an `@far` function returns for a cell: `h` is 1 plus the y of its highest block (0 for none, up to 127), `block` its id (1..255). It only packs the two numbers (`h \| block << 8`; a lamp that stands in the cell is told by adding `light << 16`, light 1 to 15, which the far map keeps in its fourth byte); see Endless worlds, the far map |
| `vox_saved() -> i64` | in an endless world: 0 when everything the player changed is safely stored, else the sum of: 1 changes are waiting or being written, 2 the store is full or refuses them (they stay in memory), 4 a stored region is damaged (the land there is made new and the region is never overwritten), 8 some changes could not be kept, 16 the cart's world files have reached their total (new regions are not stored). See Remembering what the player built |
| `vox_unsaved(x: i64, z: i64) -> i64` | in an endless world: for how many ticks the land at block (x, z) has changes that are not stored yet (its region, 512 x 512 blocks): 0 when all of it is stored, `1 << 40` when that land cannot be stored (its file is damaged). What you changed there t ticks ago is stored when the answer is t or less, whatever you changed there since. |
| `vox_world(id: i64) -> i64` | the number the next `vox_endless` world is stored under (without it: the seed). Call it before `vox_endless` |
| `vox_land(n: i64) -> i64` | the land rule the next `vox_endless` world is held at (see "Changing the land without breaking worlds"): land nobody has changed in it is made with rule `n`, at most the cart's newest (`@land(2)`); 0 or no call is the newest. Call it before `vox_endless`, like `vox_world`; it holds for that one world. Returns 1, or 0 while a land rule is running |
| `vox_world_erase(id: i64) -> i64` | forgets everything stored for world `id`; the world in play starts again from the land rule |
| `vox_world_count() -> i64` | how many worlds this cart has stored (the numbers its files are kept under). It is -1 until the store has answered (a few ticks the first time, and again after a `vox_world_erase`), 0 when nothing is stored or there is no store. Ask again each tick until it is not -1 |
| `vox_world_nth(i: i64) -> i64` | the number of the `i`-th stored world, the smallest first; 0 for an `i` outside 0 to `vox_world_count() - 1` (so ask only after the count is known). A world is listed from the moment its first region is safely stored |
| `thing_put(kind: i64, x: i64, y: i64, z: i64, a: i64, b: i64, c: i64, d: i64) -> i64` | in an endless world: makes a thing (a cow, a crate, a crop) that is kept with the land it stands on; `kind` 1 to 255 means something to the cart only, `x y z` is its block (y 0 to 127), `a b c d` are four words of your own. The same kind at the same block with the same `d` is replaced (so the stacks of a crate differ in `d`). Returns its id (1 or more), or 0 when the piece is not in the window (`vox_ready()` counts blocks, not pieces — check the returned id or wait for the piece to finish loading), the table is full (64 things a piece, 8,192 a region), a land rule is running, or the thing it would replace has not been woken yet (see `@wake`). See Things that stay |
| `thing_get(id: i64, field: i64) -> i64` | field 0 kind, 1 to 3 the block, 4 to 7 the four words, 8 the ticks since the thing last ran (what it slept; see below); 0 for an id that is gone |
| `thing_set(id: i64, field: i64, value: i64) -> i64` | changes a word (4 to 7), the ticks since it ran (8), or moves the thing (1 to 3: into another piece that is in the window and has room; it is neither lost nor doubled). Returns 1, or 0 when refused |
| `thing_del(id: i64) -> i64` | removes a thing for good. Returns 1, or 0 when it was gone |
| `thing_near(x: i64, z: i64, r: i64, kind: i64) -> i64` | lists the awake things of `kind` (0 for any) within `r` blocks of `(x, z)`, nearest first and then by id (every machine makes the same list; at most 1,024); returns how many. Read the list with `thing_nth`. Things of other kinds cost next to nothing, and a kind of which none is awake costs nothing |
| `thing_nth(i: i64) -> i64` | the id of the `i`-th thing of the last `thing_near` (0 past the end) |

#### Saving when the game is closed

A cart that is closed in the middle of play is asked to save: `leaving()` is 1 for its last ticks, and `if (leaving() != 0) { blob_save(...); }` is all it needs. What it holds at that moment goes over what is stored, so the console keeps a stored save from a cart that has never looked at it (one that is closed in its menu, where nobody has pressed CONTINUE yet):

- **Who is asked.** A cart that has saved with `blob_save` in this run, or has got bytes from `blob_load` in this run, or for which nothing is stored (a first world that was never saved). The last two only once it has run for a second. A cart with a stored save that it has not loaded is not asked.
- **What it may write.** While `leaving()` is 1, `blob_save` into a slot whose stored save this run has neither loaded nor replaced returns 0, changes nothing and writes one line into the log. Each slot counts by itself: a cart that has loaded its settings and not its world can store the settings.
- **A new game over an old save** calls `blob_save` once when it begins. From then on the slot is its own, and the save of its last ticks goes through.
- **The save before stays for a while.** Every slot is kept in two copies. However often a cart saves in its last ticks, one copy stays the one from before the closing.
- On the web the same happens when the tab is closed or hidden, when another game is chosen and when the game is started again. A second tab with the same game never writes its first save over one that the other tab has made meanwhile.

#### Water and slag that run

A cart can let a liquid run: water that leaves a spring, goes down a hill, fills a hollow at its foot and stops; slag that crawls. Five words, all of them in the world of the blocks above. A cart that never calls `vox_flow` pays nothing for them and draws every picture exactly as before.

| Signature | What it does |
|---|---|
| `vox_flow(source: i64, running: i64, how: i64, meets: i64) -> i64` | from now on the block `source` (a still liquid: the cart writes it, and so does the land) runs as the block `running` (which only the console writes). Call it once for each liquid (two at most), after `vox_new` or `vox_endless` and before the first piece of land is made, and give both blocks the liquid flag 1 in `vox_block` (the source may be a solid block too: slag is one you stand on). It holds for this world: after the next `vox_new` or `vox_endless` nothing runs until you call it again. Returns 1, or 0 with one log line when it is refused. `how`: bits 0 to 3 the blocks it reaches over flat ground (1 to 7), bits 4 to 11 the ticks a block takes (4 to 255), bits 12 to 22 the largest hollow it fills (0 to 1,024 cells), bits 24 to 27 how much thinner a block of channel makes it, of 64 (0: not at all), bits 28 to 39 the largest still pond of the land that runs out when something runs away from it (0: none; endless worlds only), bit 40: `flow_next` tells every place it comes to. `meets`: the other liquid's source in bits 0 to 6 (it sets where they touch) and the block that makes in bits 8 to 14 (0: none), a still block that is no part of a liquid |
| `vox_level(x: i64, y: i64, z: i64) -> i64` | what stands in the cell: 0 nothing, else the height in eighths of a block (1 to 8) plus 16 when it falls plus 32 when it is a source, and the way it runs (1 to 8, in eighths of a turn from +z) in bits 8 and up |
| `vox_dip(x: i64, y: i64, z: i64) -> i64` | a bucket is dipped into the cell: the source's block, or 0 for nothing. Running water is taken without loss. Of a still body it takes one source, but not when two others stand beside or under it (two sources make a third). The cell is written for you |
| `flow_next() -> i64` | the next place (a `vox_at` place) where running liquid washed a plant away, where two liquids made a block, or, with bit 40 of `how`, where it came to (each cell of a hollow that fills, too); -1 when there is none. Ask until -1: up to 4,096 places wait |
| `flow_was() -> i64` | what stood there before, for the place `flow_next` just gave (0: free air) |

**What it does.** Only sources and solid blocks are real; everything that runs is worked out from them, so the same blocks always come to the same picture, whatever happened before, a flood ends by itself, and what is cut off runs dry. Water goes down first, then sideways to the nearest place where it can fall within four blocks, and it goes a block less far for each block over open ground. A hollow of at most the size you gave in `how` that the water cannot leave fills up evenly, a layer at a time, and sinks again when it is cut off. A plant in its way is washed away (you are told by `flow_next`). Do not write the running block yourself: a running cell without a source is dry a moment later. A cart's writes are looked at when the tick ends, a blast of a hundred calls at once.

**Cost.** The running has a budget of its own in every tick, counted in the units of a cart's tick (about 1.1 ms on the handheld, and one basin that has begun, at most); what it does not get done waits for the next tick and only makes a flood slower, never different. A write beside liquid costs up to 800 units more and a box of cells about 4 units a cell; `vox_dip` costs 200 units and, in still water, 110 for each cell it has to look through for the source (at most 1,024); what the running used in a tick beyond 100,000 units is taken from the budget of the next tick of the cart (at most a tenth of it), and the `COST` line of `console_run` counts it in. A liquid that gives light (slag) repairs the light at every cell it comes to or leaves, 0.5 ms each on the handheld, so at most two cells a tick change: slag crawls.

**Bad arguments never trap.** `vox_flow` returns 0 and writes one log line when there is no world yet, when a block is not 1 to 127 or both are the same, when `running` has no liquid flag, when it reaches 0 or over 7 blocks, takes under 4 ticks a block, fills a hollow of over 1,024 cells, when it would be a third liquid, when `running` is a plant, when one block would have two parts (the running block of one liquid is the source of the other), when what two liquids make is itself a source or runs, or when a liquid that runs already would get another running block. What ran before goes on. The same call again changes nothing, so it does no harm in `@on_tick`; other numbers for the same two blocks count from then on. `vox_level`, `vox_dip`, `flow_next` and `flow_was` read: outside the world, in a world where nothing runs, or where nothing stands they give 0 (-1 for `flow_next`); `vox_dip` only writes a source it takes.

A spring on a hill, with a hollow at its foot (the world is built in `@entry`, `vox_level` shows what runs):

```ember
// A spring on a hill: water that runs down the steps, fills the hollow at the foot, and stops.
const STONE: i64 = 1;
const SPRING: i64 = 2;   // still water: a source. Only you write it
const RUN: i64 = 3;      // running water: only the console writes it
global tm: i64 = 0;

@entry
fn boot() -> i64 {
    vox_new(48, 32, 48);
    vox_tex(r"""
        66666665
        66666665
        66666665
        55555555
        66656666
        66656666
        66656666
        55555555
    """, 0);
    vox_tex(r"""
        cccccccc
        c1cccc1c
        cccccccc
        cccc1ccc
        cccccccc
        c1cccccc
        cccccc1c
        cccccccc
    """, 1);
    vox_block(STONE, 0, 0, 0);
    vox_block(SPRING, 1, 1, 1);          // flag 1: a liquid
    vox_block(RUN, 1, 1, 1);
    // blocks on flat ground | ticks a block << 4 | largest hollow it fills << 12 | a channel's cost << 24
    vox_flow(SPRING, RUN, 7 | (12 << 4) | (512 << 12) | (1 << 24), 0);
    vox_box(0, 47 | (3 << 8) | (47 << 16), STONE, 0 - 1);                         // the ground, four blocks thick
    for (let mut s: i64 = 0; s < 8; s += 1) {                                     // a hill that steps down towards the viewer
        vox_box((4 + s) << 8, 47 | ((4 + s) << 8) | ((20 - s * 2) << 16), STONE, 0 - 1);
    }
    vox_box(20 | (3 << 8) | (23 << 16), 28 | (3 << 8) | (28 << 16), 0, 0 - 1);     // a hollow dug at the foot
    vox_set(24, 12, 2, SPRING);                                                    // the spring, at the top
    return 1;
}

@on_tick
fn tick() {
    tm += 1;
    vox_cam(24 * 256, 14 * 256, 46 * 256);
    vox_look(2048, 0 - 250, 24, 0);
    vox_sky(6, 7, 0, 6 * 256);
    vox_draw();
    if (tm % 100 == 0) {             // how many cells of the hollow hold water now
        let mut n: i64 = 0;
        for (let mut x: i64 = 20; x <= 28; x += 1) { for (let mut z: i64 = 23; z <= 28; z += 1) { if (vox_level(x, 3, z) > 0) { n += 1; } } }
        tracen(n);
    }
}
```

#### Endless worlds

`vox_endless(seed)` takes the place of `vox_new` (in `@entry`, or later from the cart's own loading as Cairnlight's title does; not in `@on_reload`). The world has no edge: x and z run over 134 million blocks each way (28 bits) and y is 0 to 63. The console keeps a window of 256 x 256 columns around the camera (the same 4 MB as any world) and never moves a block when you walk; a column is kept at `x & 255`, `z & 255`. The window is cut in pieces of 16 x 16 columns, and the land of a piece comes from your own function:

```ember
@land
fn land(x0: i64, z0: i64) {          // the piece whose lowest corner is (x0, z0)
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            let h: i64 = 12 + ((x >> 3) & 7) + ((z >> 3) & 7);   // any whole-number rule of x and z
            vox_box(at(x, 0, z), at(x, h, z), 1, -1);
        }
    }
}
```

The function has two `i64` parameters (three when the land has a number, see "Changing the land") and no result, and one cart has at most one. While it runs, `vox_set`, `vox_box` and `vox_ball` write only inside its piece (what falls outside is dropped, and the log says so once per piece), `vox_get` outside it returns -1, and nothing else of the game is touched: it must make the same piece whenever it is asked (use `x`, `z` and a seed, never `frame()` or what the player did), because a piece that leaves the window is made again when it returns, and pieces are made in any order. What the player changed in a piece is kept (in memory, up to 262,144 changed cells) and put back when the piece returns.

The console calls it for the nearest missing piece first, and makes a piece in stages that can stop and go on in the next tick: the old piece leaves its slot (its light is taken away in slices), the rule runs (it is the one stage that cannot be cut: at most a tenth of a tick on the handheld for the example), the cells and heights, and the piece's light in slices of its own. A tick spends about 150,000 units on this (`kLandTickBudget`, about a millisecond on the handheld) (what a stage did not use, or went over, is carried to the next tick; always one stage runs if a piece is missing), so a piece that arrives never makes a tick long, and a piece is ready (`vox_ready`) only when its light is made. Pieces are forgotten one at a time, as their slots are needed. A piece should cost under 1,000,000 units; a slower one is named in the log with its cost, and a rule that cannot finish in 3,000,000 units leaves an empty piece and a log line. At 12 blocks a second the console keeps at least 96 blocks around the camera made; `vox_ready()` says how many are, so a cart can wait for the first 64 before it lets the player walk.

An endless world is drawn with `vox_draw()` or by a `@shader` (`walk`, `vox_see`, `vox_light3`, `vox_clear`, `vox_top`, the same words as in a world from `vox_new`); `console/examples/endless.ember` does both (the shader when `gpu()` is above 0). In a shader the places are counted from the window's corner, called home (a multiple of 16 blocks that moves only when the player crosses into another piece of 16): the eye `vox_pos()` and the cell of a `Hit` (`h.x`, `h.y`, `h.z`) are near 128 to 271 whatever the player's place, so the picture is as sharp 100 million blocks out as at the start. `vox_home(i)` is the corner itself, `i` 0 for x and 1 for z, as a whole number of the low 32 bits: the true place of a hit is `h.x + vox_home(0)` in 32-bit wrap arithmetic (compare it with another place the same way, `(a - b)` as a 32-bit difference, and the answer is exact however far out both are). A shader that hashes the true place of a block, as the example's patchwork of brightness does, draws the same land at 0, at 100 million blocks and below zero. The picture is the same to the bit for places that are a multiple of 16 blocks apart; between other places the eye's fraction differs by up to 15 blocks of the window, so the same land is seen a little differently only at the far end. The view ends where the land is ready (`vox_ready()`): a walk stops at the square of that many blocks round the eye, so a piece that is still being made is never seen; the example fades into haze toward that end. `vox_pick` still returns wide places; `vox_mark` is not drawn by the engine in an endless world (compare `h.x + vox_home(0)` with the cart's own mark). `vox_see` has no aim in an endless world (it walks every pixel). A cart may ask both `vox_new` and `vox_endless`, one after the other in the same run (Cairnlight goes from its islands to the Long Land and back from its title; what the player built in an endless world comes back only when the host keeps the regions, and changes still waiting for the store when the cart leaves the world are written all the same): the shader is made twice and the one for the world in use is drawn.

**The far map (the horizon).** A window of 256 columns shows 112 blocks at most. A cart that also has an `@far` function shows 480:

```ember
@far
fn look(x: i64, z: i64) -> i64 {        // one point (x, z) of a cell of 4 x 4 blocks
    let h: i64 = height(x, z);          // the same rule as @land, a point at a time
    if (h <= SEA) { return far(SEA + 1, WATER); }
    return far(h, GRASS);
}
```

The console keeps a far map of 256 x 256 cells of 4 x 4 blocks round the camera (1,024 blocks wide, wrapping like the window) and fills it with your function: for each cell it calls `look` with a point of the cell (the block `cell * 4 + 2`), and the result `far(h, block)` says how high the cell is (`h` is 1 plus the y of its highest block) and which block is on top. The cells nearest the camera come first, a first rough pass (one call for each 4 x 4 cells) before the exact one. Exact cells are made for the round that a view of 480 blocks can meet, sixteen cells of one piece after the other, so a rule that finds out once what is near a piece and remembers it does that once for sixteen cells; the corners beyond the round stay rough until the camera rests. The work of a tick is limited (`kFarTickBudget`, 50,000 units, up to 70,000 while the camera rides fast over a land whose rule is dear; 200,000 for one call; the same limit that stops `@land` stops it: more than 200,000 units leaves the cell empty). The function has exactly two `i64` parameters and an `i64` result, must give the same answer for the same `(x, z)`, and one cart has at most one. A cell that lies over a piece `@land` has made takes its height from the real blocks (the highest column of its 16, plants left out), so the horizon and the land never disagree; where `@land` puts something higher than your rule says (trees, towers), say so in `@far` too or the horizon will show the ground there. The sea is the water's surface (`far(SEA + 1, WATER)`), not its floor.

`vox_see(x, y, reach)` then shows the real blocks as far as they are ready and not beyond 96 blocks, and the far map from there to `reach` (up to 480); the join is a sprinkle of the pixel's dither over 12 blocks, never a line. The reach must be a global `f32` of your cart (`global g_view: f32 = 480.0f;` and `vox_see(x, y, g_view)`), the way the console finds it. A far point is a `Hit` like any other with `h.land` 1 (a real block has 0): `h.id` is the block, `h.x`, `h.z` the cell's corner (4 times its number, counted from home as always), `h.y` its top, `h.side` 0 for the top and 1, 2 for the sides, `h.far` the distance, `h.out` the face's normal. Only the real blocks have more: `vox[x, y, z]`, `vox_clear` and the light words (`vox_light3`, `vox_glow*` answer the sky's full light and no lamp for a far point) look at the near blocks only. A cart with `@far` gets the field `land` in its default `Hit`; a `Hit` of your own must declare `land: i64`. One shader colours both: branch on `h.land` for what a far point does not have. Keep the haze's distances constant (the example's are fixed numbers), not the land that is ready, or the haze moves when the land does. Without a graphics chip (`gpu()` 0) and in a world with no `@far`, `vox_see` ends where it always did.

What the player builds stays on the horizon: a made piece gives the far map its real blocks, and when the piece is left behind and its changes are kept, a far cell that is filled again takes the highest block the player kept in it if that is higher than your function says (a block the player took away is not remembered by the far map, so a hole is not a landmark). A block id that you give `far` need not be a block of your world: the far map may use one of its own (a darker ground under a forest, say) and your shader colours it.

Places in an endless world are wide places made with `at(x, y, z)` (a number below zero), for `vox_box`, `vox_ball`, `vox_mark` and `vox_path`; `vox_pick` and `vox_toward` return them. A bounded world keeps the old numbers, and a number of the wrong kind is a bad argument that does nothing. `vox_set` and `vox_get` take plain x, y, z. Numbers beyond the range are cut to its edge, and a place outside the window reads -1 and writes nothing. The eye, `vox_at` and `vox_mark` work at any distance from the origin. `vox_base`, `vox_tidy`, `vox_pack` and `vox_unpack` are not used in an endless world (they log it): the console itself remembers what the player built, see below. A big `vox_box` or `vox_ball` (over 64 cells) relights the window over several ticks, as in any world. The cart `console/examples/endless.ember` walks over hills made by a small integer noise.


##### Remembering what the player built

A cart that calls `vox_endless` has to do nothing to keep the player's work: every block the cart writes with `vox_set`, `vox_box` and `vox_ball` outside the land rule is remembered, across sessions and at any distance from home. Land only looked at is made again from the seed and costs nothing.

- The changes are kept by region of 512 x 512 blocks (32 x 32 pieces), each region a file of its own in two copies with a check sum (the web keeps the same bytes in the browser). Only a region that changed is written: when the cart calls `blob_save` (at most once a second, see "A save is one moment"), when the game stops, pauses or goes to the background, and, in a cart that has not called `blob_save` for a minute or never does, every 30 seconds (1,800 ticks). A cart that saves by itself has its land written with its saves alone, so that the land on the card is never half a minute newer than the cart's own block. A kill in the middle of a save loses at most that save.
- A region is loaded before the window needs a piece in it; until then the land there is not made and `vox_ready()` is small, so a piece never shows without the changes. A dug hole counts as much as a built block, also in the far map.
- `vox_saved()` says when it is all safe (0) or what is wrong: bit 2 when the store (card or browser) is full or refuses a write (what was saved before is not touched, the changes stay in memory and are tried again), bit 4 for a region that is damaged (both copies; it is never overwritten), bit 8 when too many changes are held in memory to keep them all, bit 16 when the cart's world files have reached their total (see below).
- `vox_unsaved(x, z)` asks the same of one place: for how many ticks the land there has changes that are not stored. A cart that keeps something of its own in its save until the land holds it (a chest the player fills: in the save at once, in the land as a thing a little later) needs this, because `vox_saved()` speaks of all the land together and one damaged region far away would hold it for ever. Note the tick you put it into the land; the land's file holds it from the moment `vox_unsaved(x, z) <= now - then`, and only then may your save leave it out.
- Several worlds: a world is stored under its seed, or the number given to `vox_world(id)` before `vox_endless(seed)`. The cart can list what is stored with `vox_world_count()` and `vox_world_nth(i)` (a menu of saved worlds, each with a button to erase it with `vox_world_erase(id)`); to start over, `vox_world_erase(id)`.
- In a browser one window writes a world: a second window with it plays on and is told (bit 2, a line in the log); so is a browser that keeps nothing for the page.
- A total for all of a cart's world files: 64 MiB on the card or in the browser's store (both copies of every region of every world; the same number on every host; each region is at most 2 MiB). When it is reached nothing already stored is lost or touched, a region that is not stored yet is not stored (and a stored one may not grow past the total), the changes stay in memory, `vox_saved()` has bit 16 (alone: bit 2 is for a store that refuses), and the log says it once (`saving: the world files of this cart reached their total limit ...`). The writes are tried again later, so erasing a world with `vox_world_erase(id)` makes room.
- Costs: a lone block is about 3 bytes: 100 hours at a block a second is 1 MB at worst, 0.2 MB for walls. Walking alone writes nothing. Half an hour of a tower every 2 seconds and a pit every 5 in the endless example stores about 0.1 MB, (the figure is for one copy; the total counts two), so the total leaves room for some two hundred hours of that.

- **A save is one moment, as far as the host lets it be.** When the cart calls `blob_save` while an endless world is in play, the console starts writing every region that has changes in the same tick (in slices, so no tick is long) and hands the blob to the host only when those regions are safe; `blob_info(slot, 0)` says 1 (writing) until then and until the host is done, 2 after. The regions go first, then the blob, so a battery that dies in between leaves the older blob beside regions that are newer by at most that one save. That half-save can be seen in two ways: a block the player *placed* is in the world and its item is still in the older blob's satchel (it is doubled), a block the player *dug* is gone from the world and the item is not yet in the older blob (it is lost). Both are one save at most, never more.
  - The regions are written for a `blob_save` at most once a second. A cart that saves more often loses nothing: each save that is let through is the newest whose regions are safe, the last one always comes through, and `blob_info` says 1 while a newer one waits.
  - A `blob_save` followed by another world (`vox_endless`, `vox_new`) waits for the regions of the world that was left, too.
  - A write that fails (the store is full) does not hold the blob for ever: the blob goes and `vox_saved()` says what is wrong. The region rests for 5 seconds; the next `blob_save` after that takes it along again (and waits for its answer), so a cart that saves every half minute has it tried again every half minute, and from the first time it works the land and the blob belong together again. A cart that does not save by itself has it tried every 30 seconds.
  - While the game is being closed (`leaving()` is 1) the blob is never held; what the cart changes in the world in those ticks is written before it.
  - A cart with no endless world, or a `blob_save` with nothing changed in the world, waits for nothing.

##### Changing the land without breaking worlds

A land rule that is changed after players have built under it lifts their houses into the air or buries them. Give the land a number and say which rule made each region:

```ember
@land(2)                                              // 2 is the newest rule this cart knows
fn land(x0: i64, z0: i64, rule: i64) {                // rule: the one this piece is to be made with
    let top: i64 = rule == 1 ? 19 : 29;               // rule 1 was flat at 19; rule 2 has hills
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            vox_box(at(x, 0, z), at(x, top - 1, z), 1, -1);
            vox_set(x, top, z, 2);
        }
    }
}
@far(2)
fn look(x: i64, z: i64, rule: i64) -> i64 { return far(rule == 1 ? 20 : 30, 2); }   // the horizon uses the same rule as the land
```

- The number after `@land` (1 to 9999) is the newest rule. The third parameter is the rule the piece is made with, and the cart must keep making old pieces the way it did: rule 1's text stays in the function as it was. `@land` with two parameters stays valid and means rule 1; a number above 1 needs the third parameter, and `@far` must name the same number.
- A region gets its number when the player first changes a block in it or puts a thing in it: the newest rule at that moment. A region that was never changed has none and takes the newest each time; a region of a world made before numbers existed (region files of formats 1 to 3) is rule 1. So a tower built under rule 1 stands on the ground it was built on, and a region nobody touched shows the new hills. The number is stored with the region's changes (region format 4, two bytes); a region of rule 1 is stored exactly as before, byte for byte, and a program that knows only formats up to 3 treats a format 4 file as a newer program's: the land there is made new and the file is never written over.
- **A world that keeps its land.** A world made when the newest rule was 1 would show rule 2 in every region nobody has touched yet, so its far land would change under the player. `vox_land(n)` before `vox_endless` holds that world at rule `n`: regions nobody has changed, and the far map, use rule `n` (at most the cart's newest) and a first change is stored with that number, until the cart calls `vox_land` with a higher number for the world (the cart's own menu: Cairnlight's GROW). Regions that were already changed keep the number they were built with, whatever `n` is. Without the call a world uses the newest rule, as before. The setting is for the one world: the next `vox_endless` starts without it unless `vox_land` is called again. The window of a running world was made with the rule it had, so a cart changes the number only before it makes the world again.
- A number greater than the cart's newest (the player went back to an older version of the game): the newest is used for that region and the log says so once.
- The far map asks with the number of the cell's region and waits for the region to load, like the land, so the horizon and the land under your feet agree.
- Where regions of two rules meet there is a seam at x or z a multiple of 512. A seam is a cliff unless the rule softens it: written as the rule 2 of the example, a piece within 64 blocks of a region border can mix its height with rule 1's height (`h = h1 + (h2 - h1) * w`, `w` a smooth step from 0 at the border to 1 at 64 blocks in). In a test land with a 16 block difference the biggest step between two neighbouring columns across the seam is 20 blocks as a cliff and 2 with the mix. The mix cannot know whether the neighbour region is of rule 1 (the console gives the piece its own rule only), so it also dips at borders with other rule 2 regions. Water and slag of the land stay still beside the air of the other rule until the player changes something beside them.

##### Many worlds in one cart

A cart can keep any number of endless worlds, each with its own number (`vox_world(id)`), its own region files and its own blob slot. Cairnlight's Long Land does (the list that THE LONG LAND opens on its title). The pattern, so that another cart can follow it:

- **A directory of its own.** One slot holds a small checked list: for each world its id, its slot, its land version, its seed, its name and the seed as the player typed it. It is written before anything else about a change of the list is. A list of a newer format is left alone: only the first world is offered then, and nothing is written over it.
- **A block names its world, so the list is never the only witness.** The game's block in a world's slot holds the world's id, its seed, its land version, its name and the seed text. A block that does not agree with the list is refused rather than read as another world. A block of a world that no list shows (the list was never stored, both its copies are damaged, a second window of the page wrote an older one over it) puts its world back into the list at the next start. A block with no id (the world that was there before the list) belongs to that first world.
- **The order of writes is the cart's to keep.** The host writes slots in no order of the cart's (the page paces each slot on its own, the handheld writes by the slot), so a step that depends on another waits until `blob_info` says the other is stored: an erase takes the world out of the directory, then empties its block (a `blob_save` of length 0), then calls `vox_world_erase`. The directory remembers the slot and the id of the erase until the last step is done, so a power cut between two steps is finished at the next start, and never leaves a listed world without its block.
- **The last save of a run is taken while another one is on its way.** `blob_save` takes new bytes also while the save before them is being written (the console hands them over after it). It is refused only for a slot whose stored save the run has not loaded (see "Saving when the game is closed"). A cart that skips a save of its clock while one is on its way must not skip the one before another world is chosen, and saves only when its globals hold a run of the world on the screen: SETTINGS on the title, and the window closes, is no reason to write a run that has not begun.
- **A world keeps its land.** The version of the land is part of the world's record, and the cart calls `vox_land(version)` before `vox_endless` (see "A world that keeps its land" above). The player grows a world to the newest rule when they choose to. A world of a version the cart does not know (a newer cart made it) is shown and not played: it would be another land.
- **A seed of the player's choice.** Seeds run from 0 to 1,073,741,823. Digits alone (no zero in front unless it is the only digit) up to that are the number, so the number a world shows can always be typed again; any other text, a greater number too, is a word: upper-cased, run through 32-bit FNV-1a (offset 2166136261, prime 16777619, over the bytes) and cut to its low 30 bits. So `lantern`, `LANTERN` and `Lantern` are one land (901145679) and `007` is a word, not 7. The cart's test pins a table of texts and numbers, so the rule cannot drift.
- **An older program meets the newer store.** The first world stays in the slot it always had, byte for byte; the directory and the other worlds live in slots a program from before the list never reads or writes. It plays the first world on and leaves the rest as it found them (`cairnlight_worlds_test` runs the game as it was before the list against a store of two worlds and compares every slot).

##### Things that stay

A cow in a pen, a crate with nine stacks, a crop sown an hour ago: they are not blocks, but they belong to a place. `thing_put` makes one; it is kept in the same region file as the blocks of the piece it stands on (two copies, a check sum, written only when something changed, counted by `vox_saved()`; looking at a thing writes nothing). When its piece leaves the window the thing goes to sleep and costs the cart no time; when the piece comes back the thing is awake again, after the blocks are in. A thing of a piece 100 million blocks away is still there when the player returns, and after a week.

```ember
const WHEAT: i64 = 1;                          // the kinds and the blocks are the game's own numbers
const SEED: i64 = 5;
const RIPE: i64 = 7;

@wake
fn woke(id: i64, kind: i64, slept: i64) {      // once for each thing when its piece comes back
    if (kind == WHEAT) { grow(id); }           // the wheat grows by the ticks it slept
}
fn grow(id: i64) {
    let s: i64 = thing_get(id, 8);             // the ticks since it last ran: a few awake, a whole walk asleep
    thing_set(id, 4, thing_get(id, 4) + s);    // word a is its age
    thing_set(id, 8, 0);                       // it has caught up
    vox_set(thing_get(id, 1), thing_get(id, 2), thing_get(id, 3), thing_get(id, 4) >= 900 ? RIPE : SEED);
}
```

`console/examples/farm.ember` is the whole game: sow wheat on the brown soil, walk 150 blocks away, come back, and the wheat is ripe; harvest it, put the grain in the crate; a cow walks in her pen. The screen says what to do next. The same walk gives the same pictures in the browser and on the handheld, from the same files.

- **`@wake`.** `@wake fn woke(id: i64, kind: i64, slept: i64)` is called once for each thing when its piece comes back into the window: after the piece's blocks and light are in, before the first tick that can see the thing (until then `thing_near` does not list it), with `slept` the ticks it slept (the same number `thing_get(id, 8)` gives). At most 256 calls run in a tick, and the calls of one tick share a budget of 300,000 units (one call may use up to 200,000): a function that only catches a plant up wakes 256 things a tick, a costly one fewer. The rest wait (hidden) and `vox_ready()` says 0 until they are done, so a game that waits for `vox_ready` never sees an unwoken thing. A thing that waits cannot be replaced either: `thing_put` at its place answers 0 and changes nothing. A game that makes a thing once ("no crate here, so put one") looks only after `vox_ready()` covers the place, as `farm.ember` does: before that the stored crate may be there and not yet listed, and a thing that moves (a cow) would be made a second time beside the hidden one. When `woke` returns the thing counts as having run: field 8 is 0 again. A cart has at most one `@wake` function; a cart without one has things that wake unchanged, with field 8 still counting the ticks they slept. In a cart that has an `@wake` function the console sets field 8 to 0 after every call, whatever the kind, so `woke` must either use `slept` or leave the kind alone knowing the count is gone. In `woke` the blocks of the piece can be read and written with `vox_get` and `vox_set` (it is the place to put a plant's picture right, or to move a cow back out of the water); `thing_put` of a new thing and moves to other pieces are possible too. A function that traps is named in the log (`wake: the @wake function 'woke' failed for the thing ...`), the thing stays as it was and the others wake.
- **What moves between the land and the cart's own block.** Half a save can only be seen where one fact stands in two files. A crate that is a thing of the land and a satchel that is in the cart's block are such a case: written in the wrong moment, a stack is in both or in neither. Cairnlight's way (`console/carts/cairnlight/long_stores.ember`): what the player changes is first an entry of a list in the block, together with the satchel; only when `blob_info(slot, 2)` says that this block is safe is the thing changed, and the entry leaves the block with the save after that (the console writes the land before the block). Nothing is lost or doubled then, whenever the battery dies.
- **Ids.** A thing has an id while it is awake. An id is never used twice in a session, and a thing that slept comes back with a new id: ask `thing_near` for the things round the player, or for the one at a known place (`thing_near(x, z, 0, kind)` finds the thing at a block), instead of keeping ids across a trip. `thing_get` answers 0 for an id that is gone.
- **The catch-up rule.** The game does not run while the player is away. Field 8 of `thing_get` says how many ticks have passed since the thing last ran, asleep or not; a cart catches a crop up with `age = age + thing_get(id, 8)` and then `thing_set(id, 8, 0)`, so a plant is exactly as old as if the player had stood beside it all the time. It is cheaper than running a field that nobody sees, and it is exact. The ticks are those of the endless world and are played ticks only: a closed game has no clock, so a crop never grows by the days the game stood closed. The clock is stored with every region that is written; a program that starts again goes on from the newest region it loads, and a thing from an older file has slept until then (the same whichever file the store hands over first). What a thing had counted when its region was last written is kept; the ticks played after that write, in a region that stayed unchanged, are not counted. A hot swap of the program keeps every thing, asleep or awake, as it was; only the function that is called changes.
- **Limits.** 64 things a piece, 8,192 a region; a full table makes `thing_put` (and a move into the piece) answer 0 and nothing stored is lost. A crate with more than four words is several things with the same block and kind and the stack number in `d`. The calls work in an endless world only, and `thing_put` only where the piece is in the window.
- **Not by the land rule.** `@land` cannot make things: the land is made again at every return, and a cow made by the rule would be a second cow each time. Wild creatures are not stored: derive them from the seed when the piece wakes. A thing is not drawn by the console: the cart shows it, usually with a block of its own as `farm.ember` does (the block is kept with the piece, as the thing is).
- **The file.** A region with things is written as format 2 (the pieces as before, then the things: a crop is about 8 bytes, a cow 12, a crate with nine stacks about 80); a region without things is written as format 1, byte for byte as before, and old files load unchanged.
- **The worlds.** `vox_world_count()` and `vox_world_nth(i)` list the worlds the cart has stored (see Remembering what the player built), so a game can show its saved worlds and let the player erase one.

`btn` and `btnp` take 0..19: 14 to 17 are the physical D-pad alone (0 to 3 also fire from the left stick and the keyboard), 18 and 19 the stick clicks where the pad has them.

**Saving.** A cart gets 128 KB in each of sixteen slots (four until the Long Land's worlds; a cart that uses only slots 0 to 3 is unchanged), kept by the host as two copies written one after the other (the older one is overwritten, so a power cut loses at most the last save), checked by a CRC, on the web in IndexedDB. Other carts' saves are never touched. A damaged slot (both copies bad) reads as state 4 and is never written over. The host hands the stored bytes over after the cart is loaded, not inside `@entry`: look for them in the first ticks. **Cost warning:** a function that names a 128 KB global array is charged 16,384 units each time it runs, and each store into it 24,576; take one slice (`let a: u8[] = buf[..];`) once per save and pass it on.

### Other

| Signature | What it does |
|---|---|
| `rnd(n: i64) -> i64` | a random number from 0 up to `n - 1`; 0 if `n <= 0` |
| `seed(s: i64)` | reseed the random numbers (same seed, same sequence) |
| `frame() -> i64` | ticks since the last cold start; 1 during the first `@on_tick` |
| `save(slot: i64, v: i64)` | store an integer in slot 0..63 (other slots are ignored) |
| `load(slot: i64) -> i64` | read a slot; 0 for slots outside 0..63 |
| `trace(s: u8[])` | add a line to the log panel |
| `tracen(v: i64)` | add a number as a line to the log panel |
| `runtime_version() -> i64` | console runtime version code (`MAJOR * 10000 + MINOR * 100 + PATCH`, e.g. `10300` for `1.3.0`) |
| `runtime_draw_version(x: i64, y: i64) -> i64` | draw the current runtime version string (`v1.3.0`) at `(x, y)` |

### `ext_math`

The pure math natives from the ember `math` extension are also available (no I/O, no side effects):

| Group | Names |
|---|---|
| `f32` | `sqrt(x)`, `sin(x)`, `cos(x)`, `tan(x)`, `atan(x)`, `atan2(y, x)`, `exp(x)`, `log(x)`, `floor(x)`, `ceil(x)`, `abs(x)`, `round(x)` |
| `f64` | `sqrt_f64`, `sin_f64`, `cos_f64`, `tan_f64`, `atan_f64`, `atan2_f64`, `exp_f64`, `log_f64`, `log2_f64`, `log10_f64`, `floor_f64`, `ceil_f64`, `round_f64`, `trunc_f64`, `abs_f64`, `pow_f64(x, y)`, `fmod_f64(x, y)`, `min_f64(a, b)`, `max_f64(a, b)`, `clamp_f64(x, lo, hi)` |
| `i64` | `abs_i64(x)`, `min_i64(a, b)`, `max_i64(a, b)`, `clamp_i64(x, lo, hi)` |

Nothing else exists: no `print`, no string functions (so no f-strings), no arrays or maps from the library,
no files and no network.

## 4. Sprites

`sprite(data, id)` reads rows of text. One character is one pixel:

- `0`-`9`, `a`-`f` (or `A`-`F`) are palette indices; `.` is transparent.
- Rows end at a newline. Spaces and tabs are ignored, so you can indent a raw string. Empty rows are skipped.
- Every row must have the same width. A sprite is 1..32 pixels wide and tall; ids are 0..63.
- A bad character or a ragged row rejects the sprite (the old one stays) and writes a line to the log panel,
  such as `sprite 3: row 2 has 7 px, expected 8`.

```ember
sprite(r"""
    ..dd..
    .dccd.
    dceecd
""", 0);
spr(0, x, y, 0);          // draw it; flags 1 = flip-x, 2 = flip-y, 4 = double size
```

A sprite can carry a **depth map**. `zsprite(data, id)` takes the same kind of rows, the same size as sprite
`id`: each digit `0`-`f` is an offset added to the pen depth, which brings that pixel nearer by 0..15 (a map can
never push a pixel back); `.` is offset 0 and writes no depth, so a glow or shadow fringe is drawn and tested
but leaves the buffer alone. The map follows the art through `spr` flips and double size. A rejected map keeps
the old one and logs one line such as `zsprite 3: map is 6x3, sprite 3 is 8x8`. Call `zsprite` after
`sprite` for the same id: every successful `sprite(..., id)` clears that sprite's map, a rejected one does not.

Sprites persist across hot swaps and are cleared only by a cold start. Put your `sprite(...)` calls in a
function such as `fn load_sprites()` and call it from both `@entry` and `@on_reload`: then editing the art
shows up on screen instantly, without a restart.

### Drawing sprites with the pixel editor

You do not have to type the rows. The pixel editor draws a sprite and writes the rows for you. The text stays
the source: the editor only changes the text between the `r"""` and the closing `"""`, and you can still edit
that text by hand at any time.

**Open it.** Put the caret inside a `sprite(r"""...""", id)` call. An **Edit pixels** chip appears at the top
right of the block. Press it, or press **Alt+P** in the code (on a Mac, Option+P), or open the **Sprites**
tab: it shows every sprite of the game as a picture, with its number, and a press on one opens it. **New sprite** there asks only
for the size. With the caret outside any sprite, Alt+P opens that tab.
**Close** or Esc shuts the editor and puts focus back where you opened it: in the code, or among the sprites.

**Draw.** Pick a colour from the 16 swatches (`0` to `f`) or the clear swatch (`.`), then paint on the canvas.
Every stroke is written to the text when you lift the pen, and the game shows it at once if the cart loads
its sprites from `@on_reload` (see above). The tools:

- **Pen** paints. **Erase** paints clear. **Fill** floods the area you press; hold Shift to replace every
  pixel of that colour.
- **Line** and **Rect** draw from where you press to where you let go (Shift or the **Filled** button
  fills the rectangle).
- **Pick** takes the colour under the pointer. You can also pick with the right mouse button, with
  Alt+click, or with a long press on a touch screen.
- **Mirror X** paints a second point mirrored across the middle column and **Mirror Y** across the middle
  row; with both on, every point is painted four times.
- **Flip H**, **Flip V**, **Rotate** (square sprites only) and the four **shift** arrows change the whole
  sprite. Shifting wraps around the edges.
- The two size boxes under the canvas (width x height) and **Resize** crop or extend the sprite from its top
  left corner. **Clear** empties it.

The canvas zooms with **+** and **-**, or with Ctrl+wheel and a two-finger pinch. When a sprite is bigger than
the view, scroll or drag with two fingers to move around. **Grid** shows the pixel lines.

**Undo.** The editor's **Undo** and **Redo** step through this sprite's own strokes, one stroke at a time.
They never undo your code. The Undo over the code still undoes everything, and the editor follows it. The history
keeps the last 1,000 steps and every stroke is a step, so after a long painting session the oldest code edits
are no longer in Undo.

**Keys.** Click the canvas (or Tab to it) first. The single keys work only while the canvas has focus:

| Keys | Action |
|---|---|
| `0`-`9`, `a`-`f` | pick that colour |
| `.` | pick clear |
| `[` and `]` | previous and next colour |
| P, X, G, L, R, I | Pen, Erase, Fill, Line, Rect, Pick |
| H, V, T | flip left-right, flip up-down, rotate |
| M, Shift+M | mirror in x, mirror in y |
| arrows | move the keyboard cursor |
| Space or Enter | use the tool at the cursor |
| Shift+arrows | shift the sprite one pixel |
| `#` | grid on or off |
| `+` and `-` | zoom in and out |

These work anywhere in the editor panel, except inside a text box or a list:

| Keys | Action |
|---|---|
| Ctrl/Cmd+Z | undo this sprite's last stroke |
| Ctrl/Cmd+Shift+Z or Ctrl+Y | redo it |
| Ctrl/Cmd+S | compile now |

Esc works everywhere in the editor, in a text box or a list too: it cancels a line, a rectangle or a stroke in
progress, otherwise closes the New form, otherwise closes the editor.

**A new sprite.** **New** asks for a width, a height (1 to 32 each), an id and a fill. It picks the lowest id
that no `sprite()` call uses yet. It then adds a whole new `sprite(...)` call. You choose where it goes:
**after this sprite**, **with the other sprites** or **at the caret**. The form starts on the first place that
fits: after this sprite when you press New while a sprite is open, otherwise with the other sprites. The form
tells you when the place will not hot-swap: a call inside `@on_tick` is parsed 60 times a second, and a call that
`@on_reload` does not reach shows new art only after Restart. The new call does not draw anything by itself. Add
a `spr(id, x, y, 0)` call where you want to see it.

**Editing text by hand.** The editor opens any sprite the game accepts. If you wrote it on one line, or with
capital letters or spaces inside the rows, the first stroke rewrites it with one row per line and says so in
the status line. If a row is too short, the editor offers **Pad rows** to fix it.

**Keep the layout tidy.** The editor writes a sprite like this, and the sprites in `console/carts/` must keep
exactly this layout:

- `r"""` ends the opening line.
- One row per line, with no blank lines between rows.
- Every row has the same indent and the same width.
- Rows hold only `0`-`9`, lowercase `a`-`f` and `.`, with no spaces inside.
- The file uses plain line endings (LF).
- The closing `"""` sits on its own line, after only spaces or tabs.

**The swatches show the raw palette.** The colours in the editor, in its two previews and in its swatches are
the palette as it is, not the screen's look. The look of the screen (Off, Crisp, Soft LCD, Warm glow) and the
backlight change how the game appears, never what the editor shows.

**Visual tilemaps.** To paint and round-trip ASCII tilemaps directly in your cart (with live sprite tile
previews, a `160x144` screen viewport guide, and zero VM changes), open the **Map** panel (`Alt+M`); see
[Visual Tilemap Editor](11-tilemap-editor.md).

## 5. Text and the font

The font is 3 x 5 pixels per glyph in a 4 x 6 cell, ASCII 32 to 126. Lowercase draws as uppercase and bytes
outside 32..126 draw as `?`. At `textscale(s)` each glyph pixel becomes an s x s block and the advance is
`4 * s` pixels. A `\n` in a string returns to the x of the last `cursor()` call and drops `6 * s`. `text`
leaves the cursor after the last glyph, so `text("SCORE "); num(score);` continues on one line. 40 columns
by 24 rows fit at scale 1. For example `textscale(2); textw("LAST EMBER")` is 78, and `cursor(0, 0); numz(42, 6)`
returns 24.

To centre text: `cursor((160 - textw("PAUSED")) / 2, 60); text("PAUSED");`.

## 6. Buttons and keys

| Bit | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Button | LEFT | RIGHT | UP | DOWN | A | B | START | SELECT | X | Y | L1 | R1 | L2 | R2 |

Pass the bit number to `btn` and `btnp`; for example `btn(4)` is A. Declare `const BTN_A: i64 = 4;` for
readability.

| Button | Keyboard | Touch or mouse |
|---|---|---|
| LEFT / RIGHT / UP / DOWN | Arrow keys, or A / D / W / S | the d-pad (diagonals work) |
| A | Z, J or Space | the A button |
| B | X or K | the B button |
| START | Enter | START |
| SELECT | Shift | SELECT |
| X / Y | C / V, or U / I | a gamepad's X / Y |
| L1 / R1 | Q / E | a gamepad's shoulders |
| L2 / R2 | R / F | a gamepad's triggers (digital: down past half travel) |
| left stick | W A S D (full deflection) | a gamepad's left stick |
| right stick | arrow keys (full deflection) | a gamepad's right stick |

Any standard gamepad works in the browser. The sticks and buttons 8..13 exist only where the device has them: the
classic touch shell and a D-pad-only pad report 0 on both sticks and never set bits 8..13. The Plus shell's on-screen sticks
and buttons count in `pad_caps()` only for a player who can only touch (a coarse pointer and no key pressed yet) or who has used
one of them since the page opened; a desktop player with a keyboard and a mouse gets no stick hints just because a cart
switched the shell on.

**Rules for carts that read the sticks.**

1. The left stick also drives the D-pad bits (pressed past about 37% of travel, let go below 27%; a push up to about 30
   degrees askew is one direction, nearer to the diagonal it is two), and on a keyboard W A S D and the arrow keys
   drive both the D-pad and a stick. A stick-aware cart therefore treats the D-pad as movement only while both sticks
   read 0 on that tick. Otherwise one push counts twice.
2. Keep every action reachable with buttons 0..7. Treat 8..13 and the sticks as shortcuts.
3. On the native app, L1 and R1 pressed together (both down within 6 ticks of each other) cycle the screen look and
   neither shoulder reaches the cart until both are released. A cart can see the first shoulder for up to 6 ticks
   before the chord is recognised, so do not bind something that cannot be undone to a single shoulder tap.

Keys work when the console has focus (click the screen, or press Esc in the editor). A very short tap is
held for at least one tick, so `btnp` never misses it.

## 7. Sound

A `tone` queues a note using the current `voice`. At most 32 notes are accepted per tick; extras are
dropped. `voice(wave, vol)` picks the wave and loudness:

| Wave | Sound |
|---|---|
| 0 | square |
| 1 | pulse (25%) |
| 2 | triangle |
| 3 | saw |
| 4 | noise |

```ember
voice(0, 8);  tone(330, 660, 90);     // a rising "jump": square, 330 Hz up to 660 Hz in 90 ms
voice(4, 10); tone(1800, 300, 260);   // a hiss: noise, sliding down
voice(2, 9);  beep(440, 120);         // a steady triangle note
voice(12, 3); tone(420, 500, 5000);   // a gust of wind: soft noise (8 + 4), five seconds
```

**Soft tones.** Every note begins within 3 ms, which is right for a jump and wrong for wind. Add 8 to the wave (8 to 12) and
the tone comes up in a straight line over the first 40% of its length and goes down to nothing over the rest, so it has no
edge at either end; it may be up to 10,000 ms long. Let one begin before the last has gone and the wind never stops. Four
soft tones sound at once, in places of their own: a fifth is not begun, and none ever takes the place of a note or of the
music. Two gusts of soft noise never begin with the same noise. Keep them low (volume 1 to 4) and far apart; a mute and
the volume hold for them as for everything.

Frequencies are clamped to 20..20000 Hz and lengths to 1..2000 ms (a soft tone: 1..10000). Sound starts after your first click or
key press (browsers insist). The speaker button on the console (or the key M) mutes everything, say to listen to
your own music, and is remembered; the button for screen and sound beside it has the same switch and the volume.

For short sounds such as a jingle, keep a sequencer in globals (a note array, an index and a countdown) and
start one note every few ticks, as LAST EMBER's `tick_seq()` does. For background music, use a tune:

### Music

A cart plays music with the music natives (`music`, `music_stop`, `music_pause`, `music_volume`,
`music_duck` and `music_pos`, listed under Sound above). A tune is plain text inside your cart. No audio
files are involved.

**Quick start.** Open the **Music** tab. It lists every tune of the game, also those you wrote by hand as `music(r"""tune NAME ...""")` in a function of your own: hear it, change it in place, or go to it in the code. A change goes into the text where it stands and touches nothing else; what the tool has no knob for (`pad`, `reverb`, `send`, `glue`, `duck`) it names and leaves as it is. What you hear in the tab is what the game plays. Press **New tune** (**Write a tune** in a game without music), pick a preset and press **Play** to hear it.
Press **Insert into code** to put it in the cart. If the cart has no music yet, the box **Start it when the
game starts** adds the calls for you: `tune_NAME();`, with the name you gave the tune, becomes the first line
of `@entry` and of `@on_reload`. The music starts with the game and keeps playing after every edit.

One **Ctrl+Z** takes the whole insert back, with the caret in the code or with focus on the panel, as long as
you have not edited the tune or the code since. After that, Ctrl+Z in the panel undoes your tune edits.

The panel writes a function with the tune inside it. Here the tune is named `hearth`:

```ember
// @tune hearth begin  gen=1 mood=calm seed=1 rolls=0.0.0.0.0
// F major pentatonic, 90 bpm, 4 bars, lead pulse vol 7. Call tune_hearth(); to play it.
fn tune_hearth() {
    music(r"""tune hearth tps 10 key F mode pentatonic lead pulse 7
lead   4.......7.9.....|5...7...7.....7.|5.......7.7.....|4...1...1.....0.
bass   r.......f.......|r.......f.......|r.......f.......|r.......f.......
arp    3...............|3...............|3...............|3...............
drums  ................|................|................|................
chords 0534
    """);
}
// @tune hearth end

@entry
fn boot() -> i64 {
    tune_hearth();
    return 1;
}

@on_reload
fn reloaded() {
    tune_hearth();
}

@on_tick
fn tick() { }
```

You can edit the text by hand, or press **Open** next to a tune in **Tunes in this cart** to load it back
into the panel. Keep the `// @tune` begin and end lines as they are, so the panel can find the block.

**How it plays.**

- One tune plays at a time. Calling `music()` with another tune name switches to it, starting at the first
  step. Calling it with the same name keeps the place and uses the new rows. Give every tune its own name.
- Your sounds are not touched. `voice`, `tone` and `beep` work as before, and the music never changes the
  current voice.
- The first note sounds in the tick that calls `music()` when you call it from `@on_tick`, and in the next
  tick when you call it from `@entry` or `@on_reload`. You do not need to call it again each tick, and you
  should not: each call costs work (about one unit for every 8 bytes of text) and changes nothing in the
  sound. Call it where the scene starts.
- The music steps after `@on_tick`, so the cart needs an `@on_tick` function for it to play. An empty one
  will do.
- The synth plays 8 main/SFX notes at once (cutting the oldest when a ninth starts), plus a **dedicated 3-voice pool for `pad` chords** so pads never cut SFX or main voices. Ducking makes more room.
- Do not give your own functions the names `music`, `music_stop`, `music_pause`, `music_volume`, `music_duck`,
  `music_pos`, `music_lane`, `music_filter`, `music_tempo`, `music_transpose`, `music_vary`, `music_section`, `music_queue` or
  `music_cue`. The console's own functions are found first, so yours would be shadowed or the cart would
  fail to compile.
- A tune that the console cannot read writes one line starting with `music:` to the Log and returns 0. The
  music that was playing keeps playing.

**Live editing.** The console keeps its own copy of the tune. After you edit the rows, press **Restart**, or
call the tune from `@on_reload` as above, to hear the new rows. If you delete a tune's block and every call
to it, the music stops at the next hot swap.

**One tune for each scene.** Pick the tune where the scene changes, and again in `@on_reload`. This is how
LAST EMBER picks the title tune or the game tune:

```ember
global g_scene: i64 = 0;                // 0 is the title, 1 is the game

fn music_scene() {
    if (g_scene == 0) { tune_title(); }
    else if (g_scene == 1) { tune_play(); }
    else { music_stop(); }
}
```

**Pausing.** `music_pause(1)` freezes the music in place and `music_pause(0)` carries on from the same step.
It does nothing while no tune plays, and starting another tune clears it.

```ember
if (btnp(6)) {                          // START
    g_paused = 1 - g_paused;
    music_pause(g_paused);
}
```

**Jingles and loud sounds.** Make room for an effect by ducking: `music_duck(ms)` makes the arpeggio and the
drums rest for `ms` milliseconds (up to 10000), and the lead and bass play on. A duck only acts on a playing
tune that is not paused. Called while no tune plays, or while the music is paused, it does nothing. For
silence under a jingle, pause the music for its length instead. To make the music quieter, use
`music_volume(v)`, from 0 to 15. It never changes your own notes.

```ember
fn jingle_start(len_ms: i64) {
    music_duck(len_ms);                 // lead and bass play on, the rest makes room
    voice(0, 10);
    beep(660, 120);
}
```

**The tune text.** `music()` takes a text of lines. The first line starts with `tune NAME`, then the
settings in any order:

| Word | Meaning | Default |
|---|---|---|
| `tune NAME` | the tune's name: a lowercase letter, then up to 23 lowercase letters, digits or `_`; the panel's function is `tune_NAME` | (needed) |
| `tps N` | ticks per step, 2 to 30 (60 ticks make a second, so a lower number is faster) | 8 |
| `key K` | `C C# D D# E F F# G G# A A# B`, or 0 to 11 | C |
| `mode M` | `major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic`, or 0 to 7 | major |
| `lead W V` | the lead's wave (`square pulse triangle saw`) and its volume 1 to 15 | square 8 |
| `bass W [V]` | the bass wave and optional volume 1 to 15 | triangle 10 |
| `pad W [V]` | the pad triad wave and optional volume 1 to 15 | triangle 6 |
| `glide G` | milliseconds a slide takes, 0 to 1000 | 60 |

Then come up to five lanes (max 16 words per line), each with one row of 16 steps per bar and a `|` between bars. A `chords` line has one digit 0 to 6 per bar (1 to 8 bars) and is required. Omitted lanes stay silent. Every row is `17 * bars - 1` characters.

| Lane | Characters |
|---|---|
| `lead` | `0`-`9` and `a`-`e` start a note on that scale degree (7 is the same note an octave up); `.` holds it; `~` holds it and slides into the next note without a new attack (the last step of a note, a note right after; the Slide tool places it); `-` is a rest |
| `bass` | `r` root, `t` third, `f` fifth, `o` octave of the bar's chord; `.` holds; `-` is a rest |
| `arp` | `2`, `3` or `4` plays the chord's notes one every 2, 3 or 4 ticks until a `-`; `.` changes nothing |
| `drums` | `1` kick, `2` snare, `4` hat; add them up, so `5` is kick and hat; `.` is nothing |
| `pad` | `0`-`6` triad degree or `c` (follows bar chord); `.` holds; `-` rests (octave 3-4, dedicated 3-voice pool) |

In `pentatonic` and `minor_pentatonic` the lead digits still count the 7-note major or minor scale.
For the lead, the panel's generator (the presets, Generate, New seed and Re-roll) only picks the five
pentatonic notes; you can still place the other two by hand.

A tune can be up to 4,096 bytes. The Log line for a bad text says what is wrong, for example
`music: lead: the row has 4 characters, need 16 for 1 bar`.

**Multi-section tunes, variation & dynamic state.** Inside a tune text (after the `tune` header), you can also add:

- `vary LANE every X [for Y] [mode M] [seed S]` — automatically varies `lead`, `bass`, `arp` or `drums` (`mode` = `scramble`, `motif`, `ornament`, `fill`, `drift`) every `X` bars (and returns to the written piano roll after `Y` bars when `Y > 0`).
- `section SNAME [tps N] [key K] [mode M] [lead W V]` — starts an alternate section (up to 4 per tune, max 16 chars, lowercase letters/digits/`_`, not `"main"`). Any omitted lane or `chords` inherits from `main`.
- `order SEC[:BARS] ...` — cycles through sections automatically on bar boundaries (e.g. `order main:4 storm:2`). Use `music_section("storm", 1)` to switch from gameplay state or `music_section("", 1)` to resume `order`.

For a complete walkthrough with runnable recipes for `vary`, multi-section tunes, `music_lane`, `music_tempo`,
`music_transpose`, `music_section`, `music_queue`, and `music_cue`, see [Dynamic Audio & Music](10-dynamic-audio.md).

## 8. Random numbers, time and saves

- `rnd(n)` returns 0 to `n - 1`. At every cold start the generator is seeded from the page, so each run
  differs; `seed(s)` makes it repeat. A hot swap keeps the generator's state.
- `frame()` counts ticks since the last cold start (60 per second). Use `frame() % 30 < 15` for a blink.
- `save(slot, v)` and `load(slot)` give you 64 integer slots (0..63), kept per cart in this browser at this page
  address, so they survive reloads, edits and cart switches. Small games keep a **best score in slot 0**: read it with
  `g_hi = load(0);` in `@entry` and write it with `save(0, g_hi);` when you beat it (LAST EMBER does this).
  Bigger games pack their whole state across the slots: HOMEFIRE puts a magic and version word in slot 0,
  the house in slots 1..37 and a checksum of slots 0..37 in slot 63, keeps its extras (job rank, dream best) in
  slots 38..47 with their own checksum, keeps its Global Scoreboard tag in slots 57..62 and leaves slots 48..56 free for remixes (see section 13). Without browser
  storage the saves last for the session, and the Saves panel says so.
- **Saves belong to one address.** Browsers keep page data per address (scheme, host and port), so another port on
  localhost, `127.0.0.1` instead of `localhost`, a preview link and the published site each start with no saves.
  To move them, open the **Saves** tab: **Save them to a file** at the old address, **Bring in a file** at the
  new one. Import lists the carts it would replace (untick any you want to keep), then restarts the running cart so
  its `@entry` reads the new slots; play since that cart's last save is lost. **Put back previous saves** swaps back
  what the last import or clear replaced. The button **Delete the saves of ...** (it names the running cart) empties that
  cart's slots. Close or reload other tabs of the page before importing, or they may write their old saves back.
- **Worlds have a file of their own.** The save file holds the 64 small slots of every cart. A cart's big saves
  (`blob_save`) and the regions of its endless block worlds are far larger, so **Save the worlds of ... to a file** in the same
  place writes those of the running cart, with its small slots, into one text file, and **Bring in worlds** takes such a file
  while that cart is open. Every world in the file takes the place of the ones the cart keeps here; the page asks
  first and puts the old ones into a file of their own. A file that is damaged, cut off or of another cart changes nothing.
  On a handheld the worlds are the files `<game>.epw*` and `<game>.epr*` beside the game: copy all of them together. While the folder of the game cannot be written (a card that is mounted read-only), the handheld saves into its own saves folder and says so in its log; the game goes on from the newer save wherever it lies, also after the folder can be written again.
- **No downloads or file picker** (some framed copies of the page): open **Copy or paste save text**. **Copy save
  text** copies the same save file as text, and **Import pasted text** reads it at the other address.
- **Ask the browser to keep saves** asks the browser not to clear this page's data when disk space runs low. It
  does not move saves between addresses, and clearing the site's data in the browser still removes them.
- **Saves seem gone?** They are most likely still at the address where you played. Open that address (the same
  host name and port) and export them. If it shows an older page without the Saves panel, open the browser's
  developer console there, run the line below, and paste the result into **Import pasted text** at the new address.
  Do this before you press anything in the game there.

```
copy(JSON.stringify({ format: 'ember-pocket-saves', version: 1, carts: ['last_ember', 'hello', 'homefire', 'warmlings'].map(function (id) { return { id: id, slots: JSON.parse(localStorage.getItem('ember-pocket:v1:saves:' + id) || '[]') }; }).filter(function (c) { return c.slots.some(function (v) { return v !== 0; }); }) }))
```

## 9. Limits and traps

| Limit | Value |
|---|---|
| Work per `@on_tick` | 2,000,000 units |
| Work per `@entry` or `@on_reload` | 10,000,000 units |
| Call depth | 256 |
| Source size | 1,048,576 bytes. The spaces at the beginnings of lines count only as long as there is room: a game that would be over the limit with them is joined without them, and your files and the places in messages stay as they are. A game of several files whose `main.ember` says `// @cart.bundle: bare` among its first comments is joined without its `//` comments (that first block stays, and so do the marks `// @tune` and `// @map` that the Music and Map panels read), and its line numbers stay those of the files |
| Compiled size | no limit; the status bar shows the ops of code after a successful build, and its log line has the exact ops and string literal bytes |
| Sprites | 64 slots, each up to 32 x 32 |
| Notes per tick | 32 from your cart, plus 12 for the music (up to 9 with a pad triad) |
| Log buffer | 8,192 bytes; each line is cut at 200 bytes |

Comments, blank lines and long names cost nothing: only compiled code and string literals count toward a
cart's size. Spaces inside a sprite's raw string are string bytes, so start sprite rows at column 0 to keep the
figure small.

The 2,000,000-unit limit is a safety net, not a target. It was measured on the ANS13 handheld (Cortex-A35, native
JIT) on 2026-12-22: a unit costs about 5 ns there for script code (more for carts that spend their time in the
drawing natives), a frame is 16.7 ms, and about 11 ms of it is the game's, which is 2,000,000 units. The browser
starts a cart on an interpreter at about 22 ns a unit, then compiles it to WebAssembly in the background (after about
half a second of play; the readout names the back end) and from then on a unit costs about 1 ns or less. Your own carts
and the bundled and official ones are compiled; a cart from a shared link, an imported file or a community Market
cart stays on the interpreter, and so does anything while **Run on the interpreter** in the menu of the three dots is ticked (or the address
has `?backend=interp`). A tick near the limit takes about 44 ms on the interpreter and about 2.6 ms compiled. The
readout at the right of the status bar shows the units of the last tick and, once 30 ticks have run, the
estimated milliseconds of the p99 tick on the handheld and in the browser; it turns to a warning when either is over
a frame. `console_run` prints the same on its `COST` line. The same limit applies on every backend, so a cart never
traps in one place and runs in another. When the JIT gets faster the limit will rise
(`tools/perf/calibrate_units.sh` re-measures it).

A "unit" is roughly one interpreted operation. The drawing natives also charge for the pixels they touch
(about one unit per 16 pixels, whether or not a depth test lets them through), and `text`, `textw`, `line`,
`circ`, `sprite` and `zsprite` add a little for their size, so a runaway drawing loop is stopped too. LAST
EMBER stays far below the limit.

When a limit is hit, or the code indexes outside an array, divides by zero or similar, the cart **traps**:
ticking stops, the last frame stays on screen, and the page shows `TRAP`, the message and the line. Click
the line to jump to it. **Resume** carries on (it reruns the next tick; sensible only if you fixed the
cause), and **Restart** restarts the cart from its initial state. Editing the source to a version that
compiles hot-swaps it in and clears the trap.

## 10. Language tips for carts

- **Prefer integers.** `f32`/`f64` and the math functions work, but integers are exact and give the same
  result everywhere (LAST EMBER is integer-only). Use fixed point: LAST EMBER
  stores positions as `pixels * 256` (`const FP: i64 = 256;`) and divides by `FP` only when drawing.
- **No literal suffixes.** Write `5 as u8`, not `5u8`.
- **Booleans are not numbers.** Write `b ? 1 : 0` instead of `b as i64`.
- **Enums:** a plain `enum E { A, B }` makes `E::A` an integer constant, handy for modes. `enum E : i64 { ... }`
  makes a distinct type: its values can be stored in or passed as an `i64`, but arithmetic needs a cast
  (`(k as i64) + 1`), and a plain integer cannot be assigned to it. Arrays of a typed enum (`E[4]`) work as
  globals, locals and struct fields, on the interpreter, the native JIT and in the browser (the WebAssembly
  compiler takes them): `global modes: Mode[4];` and `modes[i] = Mode::Run;` are fine.
- **No f-strings and no string building.** Draw pieces: `text("SCORE "); num(score);`.
- **No `yield` or coroutines** in carts.
- **A cart has no heap:** `new` and `delete` are refused when the cart loads; use a fixed array of structs
  as a pool (below).
- **Slices cannot be mutable globals.** A `u8[]` global must be a fixed array literal; for text just pass the
  raw string straight to a native (`sprite(r"""...""", 0)` or `text("HI")`).
- **Pools are fixed arrays of structs:** `struct Bullet { x: i64; y: i64; on: i64; }` and
  `global bullets: Bullet[8] = [ Bullet { x: 0, y: 0, on: 0 }, ... ];`. Initialise every element. Write
  array fields inline in a global's initializer: naming a `const` array there (`Out { arr: Z, ... }`)
  is a compile error in a `const` and gives zeros in a `global`. A scalar field or element may name a const
  (`Out { x: A + 1 }`).
- **Performance rules.** The work budget is a metering rule, not real time, and it is charged in particular
  ways:
  - An index, a field access or a view (`a[i]`, `pool[i].x`, `a[..]`) is charged for the access, not for the
    array behind it: reading one byte of a 128 KB `u8` array costs a few units, the same as in a 16-byte
    array. (Older builds charged the array's whole size on every index; a view then saved a lot, and now it
    saves nothing: `v[i]` through `let v = big[..];` and `big[i]` cost the same, about 21 units a turn of a
    loop that adds one byte.) A struct array costs about the same as a flat `i64[]` for the same fields:
    scanning 16 items of `pool[i].x` and of `flat[i * 3]` came to 361 and 378 units a tick.
  - What is still charged is a real copy: 1 unit per 8 bytes whenever a whole array or struct is read into
    a variable, assigned, passed by value or returned, and for each element of a `for` over an array of
    structs. So keep a big table in a global and index it where it lives; do not hand it around by value
    (pass a view, or nothing), and do not copy a struct out of a pool just to read one field (`pool[i].x`,
    not `let b = pool[i]; b.x`).
  - Code in untaken branches and in called functions is charged anyway, so dispatch to small functions and
    keep loop bodies small.
  - A function may hold at most 32 KB of string literals: split big sprite definitions across several
    functions (HOMEFIRE has `load_sprites_room()`, `load_sprites_items()` and more).
  - Rebuild derived data only when its inputs change, not every tick.
  - Measure with the units and the p99 milliseconds in the perf readout (and `console_run`'s `COST` line).
- **Keep an update phase and a draw phase.** Change state first, then `cls(...)` and draw. Anything drawn
  before `cls` is erased.
- **Make tuning numbers `const`.** A hot swap applies a new `const` right away; a changed `global`
  initializer only applies after Restart.

## 11. Your first cart: HELLO

`HELLO` is about fifty lines. Read it in the editor and change something.

```ember
global x: i64 = 76;            // where the spark is
global y: i64 = 62;
global hue: i64 = 12;          // palette index: 12 = AMBER
```

The `global`s are the cart's memory. They survive hot swaps: change the code and the spark stays where it was.

```ember
fn load_sprites() {
    sprite(r"""
        ..dd..
        .dccd.
        dceecd
        dceecd
        .dccd.
        ..dd..
    """, 0);
}

@entry
fn boot() -> i64 {
    load_sprites();
    return 1;
}

@on_reload
fn reloaded() {
    load_sprites();            // edited pixel art shows up at once
}
```

`load_sprites` holds the pixel art, and both `@entry` and `@on_reload` call it. Add a pixel, change `c` to `f`
or draw a whole new shape and it appears the moment you stop typing.

```ember
@on_tick
fn tick() {
    if (btn(0)) { x -= 1; }                     // LEFT
    // ...
    if (btnp(4)) { voice(0, 8); beep(440 + rnd(440), 80); }
    if (btnp(5)) { hue = 9 + (hue - 8) % 6; }
    cls(1);                                      // clear to NIGHT
    // ...
    pal(12, hue);                                // recolour the sprite
    spr(0, x, y, 0);
    palreset();
}
```

Each tick moves the spark by held buttons, beeps a random pitch when A is pressed, and cycles the colour
through the fire ramp (9 to 14) when B is pressed. `pal(12, hue)` swaps the AMBER pixels for the chosen
colour only while the sprite is drawn; `palreset()` puts everything back.

Things to try: make `x` wrap at the screen edge; change the `beep` to a `tone(200, 800, 150)`; draw a trail
by calling `spr` at the old positions; make the spark fall with a `vy` global.

## 12. Remix LAST EMBER

LAST EMBER is the default cart: an endless runner about the last ember of a campfire in a rainy night. A
bigger flame scores more but is easier to hit. It is a project of six files: `main.ember` (the header and the
list of the others) and `constants.ember`, `sprites.ember`, `world.ember`, `hazards.ember` and `hud_game.ember`.
Open them from the **Files** button above the editor (on a phone it is a button on the editor's top bar, between
Find and More), or press **Go to** (Ctrl+Shift+O) and type a name; a name is found in whichever file holds it. Here is
where to poke.

| Want to change | Where |
|---|---|
| Speed, jump and start | the **tuning consts** in `constants.ember`: `SPEED_START`, `SPEED_CAP`, `RAMP_EVERY`, `JUMP_V`, `FLARE_V`, `START_HEAT` |
| The flame's colours | `tint_flame()`: add a `pal(...)` line (an example is in the comment) |
| The art | `load_sprites()`: the flame (`S_F3A`..`S_F1B`), coal, rain drop, ice shard, sleet flake, kindling, hills and the HUD icon, all as hex art |
| What spawns and how often | `spawn()`: the `roll` picks puddles, ice shards, rain drops, double puddles, sleet and combos; `tier()` unlocks more of them with distance |
| Hitboxes | `haz_box()` (press SELECT in the game to see them) |
| Scoring | `update_play()` (points per 4 pixels, times your heat) and the kindling pickup in `update_hazards()` |
| Gravity and jump feel | `update_player()`: gravity 33 while the jump button is held and rising, 56 otherwise, 120 when you hold DOWN; the flare is a second, smaller jump once per airtime |
| Sound | the `voice`/`tone` pairs in `update_player()`, `hurt()` and `update_hazards()`; the jingle notes are in the `const` table `SEQ`, which applies the moment you edit it |
| The look of the night | `draw_world()` (sky, clouds, hills, rain, ground), `update_sky()` (the lightning) |

Ideas: add a new hazard kind (`K_HAIL`, falling hail, or `K_GUST`, a wind gust that pushes the flame) with its own sprite, spawn rule and hitbox; make the heat refill
slowly; make puddles splash when you jump over them; add a second kind of kindling that grants a shield.

For a storm, call `backlight(55)` as the lightning builds (see Backlight in section 3); keep it at 55 or more so
the HUD stays readable.

Because the game keeps its state across a hot swap, you can tune while playing: lower
`SPEED_CAP` (try 400) and the night calms at once; raise it (try 1100) and the late game gets faster (the
speed climbs slowly, so it shows after about a minute of play).

## 13. Remix HOMEFIRE

HOMEFIRE is the big cart: you look after Wick, a small candle creature, in an isometric cottage. It is about
6,000 lines in 20 files and uses the 64 save slots, so here is where things live. `main.ember` is the header and
the list of the other 19 files in the order they are joined, each under a line that says what it holds (`constants`,
`state`, three `sprites_` files, `text`, `room`, `needs_mood`, `actions`, `draw_room`, `design`, `hud_input`,
`saves`, `design_draw`, `letter_whittle`, `work_garden`, `dream`, `neighbours` and `help_start`); the **Files** button
above the editor (on a phone, on the editor's top bar) opens any of them, and **Go to** (Ctrl+Shift+O) finds a name in
whichever file holds it. Press SELECT in the game for DESIGN mode (the clock pauses) to place furniture.

**The screen.** HOMEFIRE never calls `backlight`. Try `backlight(60)` at the top of `draw_room` for a darker
room (the HUD dims too, see Backlight in section 3).

**Nights, work and events.** While Wick sleeps at night he dreams: the dream opens by itself if you are playing,
or press A on Wick (or his bed) when it chimes; four dreams take turns by a 12-night table (`DR_ORDER`), and the one just played is never offered the next night:
catch the falling stars and hop over the sleepy sheep, count sheep over a fence, catch lit fireflies in a jar, or drop
pillows on a pile, for beads and XP. Each game keeps its own best. A happy Wick earns merit at work and rises through five ranks, each paying more per shift. A calendar of
events (a market day with cheaper furniture, a starfall night, a firefly visit and rain) comes round every few
days, and the pause menu shows the next one. Tuning names for remixers: `DREAM_ON` (0 turns the dream off),
`DREAM_TICKS` (the stars round), `DREAM_GAME_TICKS` (the other rounds), `RANK_PTS` (merit needed for each rank) and `MARKET_PCT` (the market price in
percent; keep it above `SELL_PCT`).

| Want to change | Where |
|---|---|
| The pace of life | the **tuning block** under `// ---- tuning ----`: `MIN_TICKS` (ticks per game minute), `DECAY` (need loss per game hour), `WICK_LIGHT`, `START_BEADS`, `PAY_BASE`, `PAY_PER_LEVEL`, `LEVEL_XP`, the house, floor and wall prices and levels (`HOUSE_PRICE`, `FLOOR_PRICE`, `WALLS_PRICE`...), `SELL_PCT` and the whittling consts. Consts apply the moment you edit them |
| Furniture facts | the **`K_` tables**, indexed by kind 0..31: `K_SPR` (sprite), `K_W` and `K_D` (footprint in tiles), `K_FLAT` (a rug you can walk over), `K_LIGHT`, `K_SH` (sprite height), `K_PRICE`, `K_LEVEL`, `K_COZY`, `K_TAB`, `K_SEAT` and `K_SEATY`, and the autonomy and menu tables `K_V1`..`K_G2`, `K_XJ`, `K_MENU` |
| The art | the sprite functions `load_sprites_room()` (floors, walls, the door and the wall decorations), `load_sprites_items()` (furniture; kind `k` uses sprite `K_SPR[k]`, which is `7 + k` for the shipped kinds), `load_sprites_wick()` (Wick, his keepsakes and flame) and `load_sprites_ui()` (icons and cursors); `load_sprites()` calls all four, and `@entry` and `@on_reload` call that |
| Wick's colours | `tint_wick()`: it ships empty, so fill it with `pal(...)` lines, for example `pal(BLAZE, TIDE); pal(AMBER, MIST);` for a blue flame |
| Names | `item_name(k)`: one `case` per kind, each a `text("...")` call |
| The catalogue | `TAB_CARDS`: 6 tabs (REST, FOOD, JOY, CARE, DECOR, WALL) of 6 cards each; a card is a floor kind, `100 +` a wall kind, or `-1` for an empty card |

**Add a furniture kind.** Kind ids 22..31 are free, and so are sprite slots 55..60.

1. Draw the sprite in `load_sprites_items()` with `sprite(r"""...""", 55);`. Make it `(K_W + K_D) * 8` pixels
   wide (16 for a 1x1 piece, 24 for 2x1, 32 for 2x2) and up to 32 high: the cart places it by that width, so
   a wider sprite spills over the neighbouring tiles and a narrower one sits off-centre.
2. Pick a free kind, say 22, and fill in its entry in the `K_` tables: `K_SPR[22] = 55`, the footprint
   `K_W` and `K_D`, `K_SH` (the sprite's height in pixels), `K_PRICE`, `K_LEVEL`, `K_COZY` and `K_TAB` (0 REST,
   1 FOOD, 2 JOY, 3 CARE, 4 DECOR; it is informational, because the tab is decided by where the card sits in
   `TAB_CARDS`). A purely decorative piece can leave the autonomy, seat and menu entries
   (`K_V1`, `K_N1`, `K_G1`, `K_V2`, `K_N2`, `K_G2`, `K_XJ`, `K_MENU`, `K_SEAT`) at 0.
3. Add `case 22: return text("MY THING");` to `item_name()`.
4. Replace the first `-1` of that tab's six entries in `TAB_CARDS` with `22` so the catalogue shows it. Cards
   must stay packed from the left: an empty card before a filled one traps the catalogue when that tab opens.
   REST is full, so swap one of its cards out or pick another tab.

The tables are consts, so a hot swap applies them at once. Derived data (the occupancy grid, the draw order,
the light map) is rebuilt by `rebuild()`, which `@on_reload` calls after every swap. Editing a footprint table
mid-game therefore never traps: an item whose footprint no longer fits in the room is skipped until you undo
the edit. Undo it before a Restart or a page reload: a cold start drops an item that does not fit, and the next
autosave makes that permanent.

**Contract arrays.** The house lives in the globals `ob_k`, `ob_x`, `ob_y` and `ob_r` (`i64[24]` each),
`wall_k` and `wall_s` (`i64[6]`). Making one of them longer (`ob_k: i64[32]` with eight more `0`s in its
initializer, say) resets it in memory, as section 1 describes. HOMEFIRE notices this in `@on_reload` (a layout
checksum no longer matches) and reloads the game from the last save, showing `HOUSE RELOADED FROM SAVE`. The
clock goes back to the saved hour, and anything done or placed since is lost, so make such an edit just after
leaving DESIGN mode, which saves. A shorter array traps in `@on_reload`: do not press Resume (the next
autosave would write the emptied array into the save; with `ob_k`, every floor item becomes a STRAW PILE).
Edit the size back instead: the fix swaps in, clears the trap and the house reloads from the save. Another
element type (`i32`, `u8`) does not compile, so the game keeps running unchanged. Resetting `need` (`i64[5]`)
is not noticed: it just restarts the five needs at their new-game values.

**The save layout (version 1).** Every slot holds a non-negative number below 2^31:

| Slot | Content |
|---|---|
| 0 | `HF_MAGIC + HF_VERSION` (the magic and the version) |
| 1 | day, hour, today's goals, tutorial step |
| 2, 3 | beads, xp |
| 4 | house size, floor and wall style, coal, pantry berries |
| 5, 6 | the five needs (stored divided by 10) |
| 7 | the garden |
| 8..13 | wall items, two per slot (bits 0-8 and bits 9-17) |
| 14..37 | floor items |
| 38..47 | extras (all 0 until used): 38 a magic word, 39 the day written with job rank and merit, 40 the dream's night, the stars best and the game dreamt last, 41 an XP check, 42 the other dream games' best scores, 43..46 zero, 47 their checksum |
| 48..56 | free for you |
| 57..62 | the Global Scoreboard tag (the player's initials, six slots) |
| 63 | checksum of slots 0..37 |

On load the cart checks the magic and version in slot 0 and the checksum in slot 63; if either differs it
starts a new home (and, unless slot 0 is empty, logs `save: not readable, starting a new home`). Bump
`HF_VERSION` when an older build would misread the words (a field that changes meaning, a wider bit range that older builds read as part of another field): old saves are then
ignored rather than misread. A new furniture kind does not need a bump, because items are saved by kind id. A field added in bits that older builds write as 0 and mask on read, like the second wall item in each of slots 8..13, needs no bump either: old saves load as they are, and an older build drops only what it cannot hold.

**Saving.** HOMEFIRE saves by itself every game hour (12 seconds at normal speed), when Wick goes to bed, after you
place or move an item, after a sale, a style change or a house extension, when you leave DESIGN mode, when a work
shift ends, when a dream pays out, when a goal from the daily letter is done and on a level-up. **SAVE NOW** in the pause menu (START) saves at once and shows `SAVED!`; the menu's last info line says where a
reload resumes (`RESUMES DAY d HH:00`: saves keep the hour, not the minute).

**Your own saves.** Slot 0 is HOMEFIRE's save header, so a remix that wants its own `save()` and `load()` (a
best score, a counter) uses slots 48..56. A `save(0, ...)` clashes with HOMEFIRE's header: HOMEFIRE
overwrites it at its next autosave, and if the page reloads before that, the house save is unreadable and a
new home starts. Leave 38..47 alone: HOMEFIRE keeps its extras there, and leave 57..62 alone: they hold the
Global Scoreboard tag. A save file carries all 64 slots, so your slots 48..56 travel with the house.

**Save files.** The saves live in this browser at this page address (section 8). Play since the last save is not
in the slots, so it is not in an exported file, and an import that restarts the cart loses it: press **SAVE NOW**
just before you export. If you edit any of slots 0..37 or 63 in a save file by hand, the checksum in slot 63 no
longer matches, and HOMEFIRE starts a new home. The import message then shows `HOMEFIRE said: save: not readable,
starting a new home`; use **Put back previous saves** to undo it. A hand edit in slots 38..47 only makes HOMEFIRE
ignore the extras (the message says `save: extras not readable, using defaults`, or nothing when slot 38 is 0): the
house loads, and the job rank, merit, dream best and the record of tonight's dream start over (the next save clears
slots 38..47). Before you bump `HF_VERSION` in a remix, export a save file: the new version ignores the old save.

**Renaming the cart.** Saves are kept per cart, so renaming the cart orphans its saves: the renamed cart
starts a new home. To carry the house over, export a save file, change only the cart's `id` in the file to the new
name (leave the slot values alone), and import it.

Ideas: a recoloured Wick, a longer day (`MIN_TICKS` 24), cheaper furniture, or a new rug that Wick can walk
over (set its `K_FLAT` entry to 1).

## 14. Remix WARMLINGS

WARMLINGS is the swap-and-merge puzzle: fifty houses on five streets, friends who live on the board, a lane to
walk, an album and Granny's Basket. It is about 4,400 lines in 19 files. `main.ember` is the header and the list of
the other 18 files in the order they are joined, each under a line that says what it holds (`constants`, `state`,
three `sprites_` files, `board`, `cascade`, `goals_phases`, `tips`, `draw_board`, `mantel_album`, `wishes_results`,
`lane_basket_helpers`, `sound_saves`, `draw_results_album`, `draw_lane_basket`, `lifecycle` and `tunes_boot`); the
**Files** button above the editor (on a phone, on the editor's top bar) opens any of them, and **Go to**
(Ctrl+Shift+O) finds a name in whichever file holds it.

| Want to change | Where |
|---|---|
| How play feels | the **tuning block** in `constants.ember`, under `// ---- tuning (a hot swap applies these at once) ----`: `SWAP_T`, `POP_T`, `RISE_MAX`, `END_HOLD`, `HINT_IDLE` and the `PTS_` points |
| A house | the `LV_` tables in `constants.ember`, one entry per house: `LV_MOVES` (the moves) and `LV_GOAL_A` and `LV_GOAL_B` (the goals, each `kind * 100000 + target`), with the layout tables beside them |
| A friend's colours | `tint_friend(f)` in `draw_board.ember` ships empty; the comment in it shows the `pal(...)` line to add |
| The art | the hex art in the `load_sprites_` functions: `load_sprites_board()` and `load_sprites_friends()` in `sprites_board.ember`, `load_sprites_wave2()` and `load_sprites_lane()` in `sprites_wave2_lane.ember`, `load_sprites_wave3()` in `sprites_wave3.ember` |
| The tips | the `TIP_` tables in `constants.ember` say where each tutorial runs; the words and the screen tips are in `tips.ember` |
| The music | the five tunes in `tunes_boot.ember`, and `music_scene()` below them, which picks one for each screen |
