# plan_CART_PALETTES: a game chooses its own 16 colours

**Status:** plan, 2026-12-22. Branch `spec/cart-palettes`, from `origin/master` 2c27980. Line references are to that commit.
Nothing here is built. The pictures come from throwaway probes (section 11).

**The user, 2026-12-22:** "What if we let games register their own colour palette on start-up for the 16 colour palette. That
way we're not locked to one set of colour scheme for all games. We can have each game pick their favourites for the runtime.
Alternatively, we could have a setting in the main menu that lets you choose your console's colour palette. Because not every
game may wanna have a colour palette leaning so far towards fire colours and lacking greens and purples and other shades."

**And for the block game:** "I actually do like the ember look on the block game. But yeah, see if there's any colours that
were not really utilizing and update the palette so we can get the most colour range. For example, I think we need some green,
maybe a darker muted green, but something". Section 7.1 answers this.

**Contents:** 0 Summary. 1 The cart API. 2 What is drawn that is not the game's art. 3 The display. 4 The tools. 5 A
console-wide setting. 6 Compatibility. 7 Palettes. 8 Stages, tests and order. 9 Risks. 10 Decisions. 11 Evidence.

---

## 0. Summary

**Recommendation: each game picks its own palette, with one call at start-up, and may change it while it runs.** A game that
never calls it looks exactly as it does today. The main menu gets no setting that recolours games.

| Topic | Choice |
|---|---|
| Set the colours | `palette("16 hex colours")` in the cart, next to its `sprite()` calls |
| Change them while running | Yes: `palette_fade(target, t)` for day and night, dusk or underwater, and `palette_set(i, rgb)` for one colour. Neither draws a pixel |
| Bad text | Changes nothing, writes one log line, returns 0 |
| Reset | Every launch, Reset and return to the launcher starts from the console palette. A hot swap keeps the colours |
| Glow | The cart marks which of its colours are lights (`ffb53d*4`). The slot numbers no longer decide |
| Shared scoreboard | `palette_ui(slot)` finds a readable colour in any palette |
| Launcher, icons, Market | Stay in the console palette |
| Shaders | No change. Only the lookup table is built differently |
| Existing games | Same pixels, frame hashes, saves, Market files and glow |

What the probes showed:

1. **The native host is nearly ready and the web page is not.** `pocket_sdl.cpp:445` compares the palette every frame. `app.js`
   reads it only at start and reboot (lines 1640 and 3280).
2. **A palette change costs a second full draw today** (120 draws for 60 frames, measured), **and it gets round Calm**: a flash
   made with the palette rose 0.997 in one frame, where Calm allows 0.015. Both are fixed in Stage 2.
3. **Glow cannot be worked out from the colour.** FROST and SPARK are both near white, and only SPARK is a light. So the cart says.
4. **The shared scoreboard becomes unreadable** in other palettes (`cart_palettes/scoreboard_overlay.png`).
5. **Adding any native can break a published cart** that has a function of the same name. Section 1.5 closes that hole.

---

## 1. The cart API

### 1.1 Four natives

They take the next free numbers when they merge (90 is `stick`, 91 to 106 are the block renderer's).

| Native | What it does |
|---|---|
| `palette(data: u8[]) -> i64` | Sets all 16 colours and their glow, and makes them the **base**. 1 on success, 0 on bad text |
| `palette_fade(data: u8[], t: i64) -> i64` | Shows a mix: `t` = 0 is the base, 256 is `data`, clamped between. The base does not move, so a fade never drifts. 1 or 0 |
| `palette_set(i: i64, rgb: i64)` | Shows `rgb` (0xRRGGBB) in slot `i & 15`, until the next `palette` or `palette_fade`. For a pulse or a shimmer |
| `palette_ui(slot: i64) -> i64` | The slot of this game's palette to use where the console's own screens use `slot`. For shared overlays (2.2) |

```
fn load_art() {
    palette(r"""
        0b0e14:VOID    151b27:NIGHT   212a3a:DUSK    35425a:SLATE
        34503a:MOSS    687891:FOG     a5b2c4:MIST    dde5ee:FROST
        3e1316:CINDER  8e1d19*1:EMBER d4401c*2:FLAME 85552f:TIMBER
        ffb53d*5:AMBER efd08c:SAND    83995e:LICHEN  4b9bc9:TIDE
    """);
    sprite(...);
}
@entry fn boot() -> i64 { load_art(); return 1; }
@on_reload fn reloaded() { load_art(); }      // all 19 carts in the repo already have this hook

fn night(t: i64) {                            // called each tick: 0 is day, 256 is night
    palette_fade(r""" 04060d 0a1020 ... 1f4a80 """, t);
}
```

**Why at run time as well as at start-up.** The framebuffer holds slot numbers, so changing the 16 colours changes the whole
picture for a few units a tick. `cart_palettes/palette_fade.png` shows it. `palette_fade` is a native because the alternative is
16 calls and 48 interpolations a tick in every cart. The limits, for the guide:

- One set of colours per shown frame. The last call in a tick wins, and there are no per-row palettes.
- It moves every pixel of a slot, HUD included. A game that draws its sky and its HUD text in one slot cannot darken one of them.
- `backlight()` stays the right tool for a plain dimmer, and `light()` for a lit area in a dark room.

`pal(a, b)` is separate. It swaps which slot a drawing uses, `palreset()` undoes only that, and neither touches the 16 colours.

### 1.2 The text

16 colours separated by spaces, tabs or newlines. Each is `[#]RRGGBB`, then optionally `*0` to `*6` for glow, then optionally
`:NAME` (a capital letter, then up to 9 capitals, digits or `_`). The core skips names; the tools show them (section 4). At most
1,024 bytes. `palette("default")` and `palette_fade("default", t)` mean the console palette.

The mix, per channel, in integers: `(base * (256 - t) + target * t + 128) >> 8`. Glow mixes the same way. It is the same on every
backend. Cost: `len >> 3` units, as `sprite()`.

**Rejected:** a `// @cart.palette:` header line (cannot change at run time, and three parsers must agree); 16 `palette_set` calls
(half a palette on a typo); built-in palettes by name (changing one later would change shipped games; the IDE inserts text instead).

### 1.3 Bad input

All or nothing. The colours on screen stay as they were, the call returns 0, and one line goes to the log:

| Input | Log line |
|---|---|
| Empty | `palette: empty` |
| 15 or 17 colours | `palette: 15 colours, want 16` |
| `ffb53`, `gg0000` | `palette: colour 5 'ffb53': want 6 hex digits` |
| `ffb53d*9` | `palette: colour 13 'ffb53d*9': glow is *0 to *6` |
| Bad name | `palette: colour 13: name is up to 10 of A-Z 0-9 _` |
| Over 1,024 bytes | `palette: text too large (max 1024 bytes)` |

The core does not refuse an ugly or unreadable palette. The IDE warns about it.

### 1.4 When the colours reset

`device_reset` (`console_device.cpp:48`) sets the console palette. That one line covers most of the table.

| Event | Colours |
|---|---|
| Launch, Reset, cart switch, return to the launcher, recovery after a crash | Console palette, then the cart's `@entry` sets its own. No frame is shown in between |
| Hot swap | Kept, then `@on_reload` runs. If the new source no longer contains `palette(`, the console palette comes back (the rule music already follows for a tune the source no longer names) |
| Compile error | Unchanged: the old program keeps running |
| Trap | Frozen with the picture. Resume carries on |
| Saves | Never touched. A game that offers a choice of colours saves its own number |

### 1.5 A new native must not break an old cart

Measured: a cart with its own `fn light(...)` fails to compile, because the native wins. When the signatures match, the cart's own
function is silently never called. So any published cart with a `fn palette` would break. None of the 6,250 functions in the repo's
carts clashes, but community carts cannot be checked from here.

**The rule:** in `compile_inner` (`console_runtime.cpp`), after `build_native_table`, drop each native whose name the cart defines
as a top-level function. It is console only, about three lines, and also protects carts from `stick` and `vox_*`. It has not been
tried yet, so Stage 1 tests it first.

---

## 2. What is drawn that is not the game's own art

### 2.1 Screen by screen

| Screen | Who draws it | Result |
|---|---|---|
| Web pause, trap and crash panels, Log, chips | HTML over the canvas | Not affected |
| Native trap | Nothing: the picture freezes and the error goes to stderr | Not affected. The planned native TRAP and PAUSED panels (GA-POCKET-06) must be drawn by the host in its own colours, not into the framebuffer |
| Launcher and its Market pages | The launcher cart | Console palette, because a launch resets it |
| Web Market browser | HTML, icons as true-colour images | Not affected |
| A game's own pause menu and HUD | The game | Its own choice. The IDE checks contrast |
| **Shared scoreboard** and its `SEL: GLOBAL SCORES` hint | `scoreboard.ember`, copied into each cart, with fixed slot numbers | **Breaks.** Section 2.2 |
| Screenshots (`--dump-ppm`, `--dump`, `--dump-lit`, window dumps) | Read `ec_palette_rgba()` when they write | Correct as they are. `console_run` adds one `palette t=N fnv=...` line when the colours are not the console's |
| Tools that recover slots from a PNG (`tools/display/frames/dump.py`) | Match colours | Only valid in the console palette. They must refuse other pictures |

### 2.2 The scoreboard

`palette_ui(slot)` returns `slot` unchanged while the console palette is on. Otherwise:

- slot 0 maps to the darkest colour; slots 1 and 2 to the nearest colour that has 7:1 contrast with the lightest;
- every other slot maps to the nearest colour with 5:1 contrast on all three of those, or else to the lightest colour.

"Nearest" is the icon decoder's distance. Contrast uses squared channel values, so it is all integers.

Run through the core with the real overlay, over the slots the overlay uses for text: the worst contrast is 6.7 on CAIRNLIGHT, 5.6 on HEATHLAND and 7.7 on
HOMESTEAD. Over 14,780 random palettes with a light and a dark colour (7:1 or more) the worst was
4.3, and 90 of them were under 4.5.

The overlay becomes v3: colours go through `palette_ui`, and the selected letter is dark on light instead of light on red.
**Only carts that call `palette()` take v3.** The others keep their file, so their text, hashes and scoreboard entries do not
move. `scoreboards_test.cjs` then checks that a cart has v3 exactly when it calls `palette(`.

Rejected: switching to the console palette while the board is open. The game shows round the panel's edge and would change colour,
and the title-screen hint would still be broken.

### 2.3 Icons

An icon is decoded to the nearest console colour (`console_catalog.cpp:36`). The console palette has no green or purple, so a green
icon turns grey and amber (`cart_palettes/icons.png`).

**Rule: `icon.bmp` is drawn in the console palette, as today.** The publish page shows the launcher's version before you publish,
and warns when it was made from a screenshot of a game with other colours. True-colour icons would need more than 16 colours on
the launcher's screen, which the console does not have.

---

## 3. The display

### 3.1 Getting the colours to the screen

- `ec_palette_rgba()` keeps its signature and returns the shown colours. It points at the device instead of a constant.
- A new export, `ec_palette_glow()`, returns 32 bytes: 16 glow values (0 to 96, sixteen per mark) and 16 warmth values (0 to 255).
- The web page compares the 64 + 32 bytes each frame, just before `renderer.draw` (`app.js:1976`), as the native host already does.
- `render.js` and `ScreenModel` get `syncPalette`. It stores the new colours and marks the frame dirty, and the frame's own draw
  shows them. `setPalette` keeps its behaviour for start-up, so the recorded test sessions stay valid.

### 3.2 Glow

Today `presets.json` gives a bloom weight per slot, and slots 8 to 14 get an orange halo. With other colours in those slots the
wrong things burn: in the top row of `cart_palettes/glow.png` the moss and the beach glow.

**The mark is a step on the existing ramp.** `*n` uses the weight that slot `8 + n` has in the current look: `*1` as EMBER, `*4` as
AMBER, `*6` as SPARK. No mark means no glow. So every look keeps its character, and the console palette is simply
`EMBER*1 FLAME*2 BLAZE*3 AMBER*4 GLOW*5 SPARK*6`. Written that way it gives **today's table byte for byte: 303 of 303 cases** (3 looks,
101 brightness floors), and one value off by a sixteenth is caught.

**The halo's tint:** the orange filter applies to colours with R >= G >= B, as the fire colours have. Other lights get a halo of their
own colour, so a green lamp glows green. A fade mixes the tints as it mixes the colours, so nothing pops.

### 3.3 Backlight, light plane and shaders

They multiply the shown colour, whatever it is, so they work unchanged. No GLSL changes on either platform. The WebGL-off path and
the native flat path read the same table.

### 3.4 Calm

1. The palette goes through the frame's normal draw, so the flash limiter sees it. Today it does not (section 0, finding 2).
2. Each channel of the shown palette moves at most 16 of 255 per frame. A full swing takes 16 frames, so the fastest flicker is
   under 2 flashes a second. This also covers red to blue at equal brightness, which the brightness limiter cannot see.
3. A cart launch snaps to the new colours, so a game never opens in the launcher's.

With Calm off a cart may cut hard, as it can today with `cls`.

### 3.5 Cost

Building the table takes 9 us in C++ and 22 us in JavaScript on the build PC, and today it is built three times per change. The plan
builds it once. The ANS13 cost is not measured. Stage 2's limit: a fade on every frame adds at most 0.3 ms at p99 there.

---

## 4. The tools

A small shared parser, `EP.Palette` in a new `web/console/ide_palette.js`, finds the `palette(` and `palette_fade(` texts in the
cart's files and reads colours, glow marks and names. Everything below uses it.

| Tool | Today | Change |
|---|---|---|
| **Palette panel** (new) | None | Opens from a `palette(` text or the toolbar. 16 swatches, a colour picker, glow and name per slot. It previews on the running game without recompiling, and writes the text back in one undo step. **Insert** offers the palettes of section 7.2 |
| Panel checks | None | Warns when slot 7 (the default pen) is under 4.5:1 on slot 0, when two colours look the same, also to a colour-blind player, and when no colour is marked as a light |
| Sprite editor | The canvas uses the live colours but the buttons use fixed CSS (`.pal-N`), so they would disagree | Both use the cart's text, with a choice of which one when there are several (day, night). Names come from the text |
| Tilemap editor | Same split | Same fix |
| Code editor | Sprite digits coloured by `.sw-N` | The CSS uses variables set from the cart's palette. The lexer must also learn that a `palette(` text is not sprite art: 16 plain hex colours look exactly like it (`ide_lex.js`, beside the `zsprite` case) |
| Docs | Shows the live palette under fixed names | Always the console palette, plus a page on choosing colours |
| Music tool | Lane colours come from the live palette | Pinned to the console palette |

---

## 5. A console-wide palette setting in the main menu

`cart_palettes/console_wide_setting.png` shows what it does to games drawn for the console palette. With HOMESTEAD forced on them,
LAST EMBER's flame turns blue and its title sinks into the background, UPDRAFT's title nearly disappears, and WARMLINGS' treats
lose the colours you match them by. Art uses a slot because of its colour, and the setting breaks that link. The player would
blame the game.

There is a version that works. **MOSSBANK** (bottom row) keeps every slot within 4 lightness points of the console's, with no
light-dark pair reversed in 115. HEATHLAND reverses 20 and HOMESTEAD 33. So a setting that offered only such tints would stay readable.

**Recommendation: build per-game palettes only.** They answer the user's reason (games that want other colours), and the author
sees the result. If the user still wants a menu setting:

- **Menu colours** (Stage 6, small): the launcher alone offers a few order-keeping tints of itself. Games are not touched.
- **Tints for old games**: possible, by that measured rule, off by default, and never on a game with its own palette. Not planned.
- **A colour-vision filter** is a different thing and a good one: a host setting like Calm that shifts the 16 shown colours. It would
  work with every palette and cost nothing per pixel. It deserves its own plan.

---

## 6. Compatibility

| Thing | Why it does not change |
|---|---|
| Existing games' pictures | The console palette is the start state, and its table is identical (3.2) |
| Golden frame hashes, `ec_stat(3)`, `pget` | They cover slot numbers, never colours. Turning a palette on moves no hash either |
| Saves | Not involved |
| Scoreboards | Cart text is unchanged unless a cart opts in |
| Market files and signatures | Unchanged. A published cart that calls `palette()` does not compile on an older console, so it needs `min_runtime_version` |
| Runtime version | Stays 1.2.0 until the first Market cart uses a new native, then 1.3.0 (10300). This is the rule already agreed for `stick` |
| C ABI | One added export. `ec_abi_version` stays 1 |
| Community carts | Protected by 1.5 |

---

## 7. Palettes

`cart_palettes/swatches.png` shows them all. They were made here from the roles each needs. Compared with eight well-known 16-colour
palettes (from memory: PICO-8, Sweetie 16, DB16, C64, Arne 16, Endesga 16, NA16, CGA), none shares an exact colour, and each
is further from its nearest neighbour (6.3 or more, mean colour distance) than the closest two of those eight are from each other (6.0).

### 7.1 The block game: CAIRNLIGHT

For the block game only. The exact values, uses, shade table and trial textures are in
`cart_palettes/block_game_palette.json`. `cart_palettes/block_game_compare.png` shows today's palette and both proposals.

**What is hardly used.** The shares measured by the coordinator are right (re-measured, equal to 0.1%), with one correction: 11 and
14 are not unused. They cover 48 and 14 pixels in total over the seven views. 11 is the shaded side of sand. 14 is the cairn's fire and the
heart of an emberstone vein, so it cannot simply be dropped: its job has to move.

**Where the four slots came from:**

| Slot | Was | Becomes | What is lost |
|---|---|---|---|
| 4 | STEEL `4b5a70` | **MOSS `34503a`**, dark muted green | One of eight greys. 5 moves to `687891`, between the old 4 and 5, and 3 to `35425a`, so the steps stay even |
| 11 | BLAZE `f47b1b` | **TIMBER `85552f`**, brown | Orange. FLAME and AMBER cover fire and dusk |
| 14 | SPARK `fff8e7` | **LICHEN `83995e`**, light muted green | A second white. A fire is now AMBER with a FROST heart |
| 13 | GLOW `ffe38b` | **SAND `efd08c`**, muted | The bright yellow beach. In return it is also the light side of wood |

The other slots keep the console's colours. The grey was taken from the middle and not the dark end on purpose: with one dark grey
fewer, the cave walls merged into one shade.

**Why brown for the last slot.** What the player builds (boards, the jetty, roofs, doors, tools) then never looks like what the
island grew. It is also the shade that sand needs once orange is gone. A blue would only be seen at the lake. Purple for rare finds is
left out: a slot used on a few blocks is what we are removing.

**Where the new colours go:**

- **Greens mark water, shelter and age.** Mossy turf within three blocks of water or two of a trunk, ferns on some of it, the lowest
  courses of a cairn, and stone near a cave mouth. Then moss is also a clue: it leads to water and to caves. Measured on the views:
  2 to 4% of an outdoor picture near them, 0 on the bare hill, 1% in the cave. The ground stays grey.
- **TIMBER:** boards, jetty, hut, crates, tool handles, tree rings, the shaded side of sand.
- **SAND:** beaches, the light side of cut wood, straw.
- **AMBER means light and nothing else**, marked `*5`: veins, lamps, hearths, the cairn's fire and the dusk horizon.

Readable text: FROST has 15.2, 13.6, 11.3 and 7.9 to 1 on slots 0 to 3; AMBER 11.0 and LICHEN 6.1 on VOID. For red-green colour
blindness, MOSS against the red earth is as distinct as the two darkest greys are to anyone (7 against 6), so moss must also keep its own
texture.

**The alternative, DEEP WATER:** one green (`3f5a3c`), with slot 14 a deep blue `235482` for deep water and slot 15 a little lighter
(`5aa7cf`). The lake looks better. But a single green has no lit side, so moss and ferns look flat, and blue appears only at the
water. Only slots 4, 14 and 15 differ, so switching later is cheap.

**Recommended: CAIRNLIGHT**, because the user asked for green, and two greens make it read as something growing.

**What this needs from the block game's branch now:** `kShade` in `console_vox.cpp:143` is a fixed table for the console palette. With
these colours it would shade LICHEN to SAND and TIMBER to FLAME. The cart must be able to set it, for example `vox_shade(data)`
with the five 16-digit rows in the JSON. That is easy before the renderer's API is frozen and awkward after.

### 7.2 Starter palettes

Inserted as text by the palette panel, so a later edit never changes a shipped game. In all of them slot 0 is the darkest and slot 7
is a light text colour, so the default pen works.

| Name | For | Colours, slot 0 to 15 |
|---|---|---|
| **MOSSBANK** | A game already drawn in the console palette: green stone, violet accent, the same fire | `0a1013 121d23 1d2d30 2b463b 476a40 749653 b0c58e dcead6 3e1316 8e1d19*1 d4401c*2 f47b1b*3 ffb53d*4 ffe38b*5 fff8e7*6 977be0` |
| **HEATHLAND** | New art with real greens and purples | `18112b 33204f 5b3b8c 9168c4 123f38 2a7f55 83c45a f6f0dd 4c2433 b23a72 da7a4e f3cd66*4 474a68 9391b5 d6bcf2 4fb5a5` |
| **HOMESTEAD** | New art with grass, earth, stone, wood, water and sky, each with a dark, base and light shade (dirt and wood share browns, water and sky share blues) | `0f1420 3e4656 6f7a8a a4b0bb 1f5236 3a8c3c 84c23f fcf7e6 3b2318 71462a a86c3a e0ab5e*3 1a3a70 2a70b8 5fb0e0 bbe4f5` |
| **REEF** | Bright arcade art: teal, coral, pink | `0a152b 1a3059 28619a 41a5c6 0b4a4b 128c7c 58d2a6 fdf4e2 4c1c46 aa2d63 f0605f fb9f62 ffdc80*5 8f6cdb f5a8cb 97e8f2` |

`cart_palettes/mosskeep_recoloured.png` shows Mosskeep with MOSSBANK: one `palette()` call and no art changed. The third row shows
HEATHLAND forced on it, for comparison.

---

## 8. Stages, tests and order

### 8.1 Stages

| Stage | What | Files | Done when |
|---|---|---|---|
| **1. Core** | The four natives, `ec_palette_glow`, reset and hot-swap rules, the name rule (1.5), native counts, the IDE's and the Market reviewer's native lists, the guide. Both web modules rebuilt and re-stamped | About 20: 5 in `console/core`, `CMakeLists.txt`, `console_run.cpp`, 3 tests and a fixture, `editor.js`, `ide_lex.js`, `docs_ui_test.cjs`, `mock_console.js`, both copies of the reviewer's list, the guide and its generated data, the modules and stamp | The core tests below pass on the interpreter, the JIT, wasm and wasm2js |
| **2. Display** | `syncPalette`, glow marks, Calm, one table build per change | About 17: `tools/display` (4), `web/console` (3), `console/display` (4), `console/native` (2), 4 tests and their vectors | The display tests below. An ANS13 run |
| **3. Shared screens** | Scoreboard v3, its test, the icon preview on the publish page | About 5 | Overlay pictures in five palettes, looked at |
| **4. Tools** | `ide_palette.js`, the panel, the sprite, tilemap and code editor fixes, docs, music tool | About 15 | A person changes a colour and sees it in the game, the sprite editor and the code |
| **5. First games** | The block game sets CAIRNLIGHT on its own branch. Mosskeep with MOSSBANK if the user likes the picture | The games' own | The user has seen it on the device |
| **6. Optional** | Menu colours (section 5) | About 4 | Only if the user asks |

Stages 1 and 2 go in one PR. After Stage 1 alone the web page would show a game's art in the wrong colours.

### 8.2 Tests and their controls

| Test | Control that must fail |
|---|---|
| Every shipped cart, 600 ticks: colours and glow stay the console's | A fixture cart that calls `palette()` |
| `golden.txt` and all cart hashes unchanged. One cart with and without `palette()` gives equal frames | Let `palette()` write `palmap` |
| About 25 texts, good and bad, with exact log lines. After bad text all 64 bytes are as before | Store colours while parsing |
| Reset, launch, return, hot swap, trap (1.4), one case each | Drop the line in `device_reset` |
| `palette_fade`: exact at 0 and 256, clamped, no drift after 1,000 calls. Same vectors in C++ and JS | Fade from the shown colours instead of the base |
| `palette_ui`: identity on the console palette, contrast on 10,000 random palettes | Nearest colour without the contrast rule |
| Name rule: a cart's own `fn palette` compiles and is the one called | Without the rule it does not compile (seen today) |
| The table: 303 default cases identical, and new vectors for marks and tints, in JS, C++ and `ref.py` | One glow value off by 1/16 (seen to differ) |
| 60 frames with 60 palettes make 60 draws and 60 table builds | Today's path: 120 draws |
| Calm: a dark-to-white palette flash rises at most 0.015 a frame. No channel moves more than 16 | Today's path: 0.997 |
| Chromium and the native GL test: with the look Off, screen pixels equal the cart's colours, and the launcher's are the console's after a return | Skip the per-frame compare |
| Lexer: a `palette(` text is not coloured as sprite art. Sprite editor: button and canvas colours agree | Today's code |

House rules apply: the five scripts we must not run stay unrun, and every "readable" claim is also looked at.

### 8.3 Order against the open work

Each of these rebuilds both web modules, so each merge after the first must take master, rebuild and re-stamp. Never pick one side
of a module conflict.

1. **PR #75** (sticks), then **PR #74** (JIT by default). Both are finished, and the block game already contains both.
2. **`feat/music-slide-lead`.** It is built, and overlaps this work only in lists, docs and the stamp.
3. **Palettes, Stages 1 and 2.** Start once #75 and #74 are in, since both change the same core files.
4. **`feat/block-game`.** The renderer does not wait for palettes. Its **final textures do**, and it needs a settable shade table now
   (7.1). Until Stage 1 merges, it can judge colours with renders and the JSON.
5. Palettes, Stages 3 and 4. Romi's Castle (#57) is not affected.

---

## 9. Risks

| Risk | Answer |
|---|---|
| The new names break a published cart | The rule in 1.5. Also search the published carts for the four names before merging |
| The block renderer freezes with a fixed shade table | Tell that branch now (7.1) |
| Glow by mark looks wrong in some look | The marks reuse the tuned ramp. `glow.png` is through the real shaders |
| Fades cost too much on the ANS13 | One draw and one table build per frame, with a limit in Stage 2. Not measured yet |
| Authors pick unreadable colours | Panel warnings, starter palettes, `palette_ui` for the shared overlay |
| Games stop looking like one console | They share the screen, the font, the launcher and the looks. It is also what the user asked for |
| Green, brown and blue blocks look like a well-known block game | CAIRNLIGHT keeps grey ground and flame trees. HOMESTEAD should not be used for the block game |

---

## 10. Decisions for the user

Work goes ahead on the defaults.

| # | Question | Default |
|---|---|---|
| 1 | May games change colours while running, or only at start-up? | **While running too** |
| 2 | The block game: CAIRNLIGHT (two greens, brown) or DEEP WATER (one green, brown, deep blue)? | **CAIRNLIGHT** |
| 3 | A palette setting in the main menu? | **No.** Menu colours for the launcher alone if you want one |
| 4 | Recolour Mosskeep with MOSSBANK? | **Not until you say yes to the picture** |
| 5 | Icons stay in the console palette, so a green game has no green icon? | **Yes** |
| 6 | Plan a colour-vision filter separately? | **Not now** |

---

## 11. Evidence

All in `docs/planning/cart_palettes/`:

| File | Shows |
|---|---|
| `block_game_compare.png` | The block game: today, recommended and alternative, seven views at 3x |
| `block_game_palette.json` | The block game's values, uses, glow, shade table and trial textures |
| `swatches.png` | Every palette with hex values |
| `mosskeep_recoloured.png`, `console_wide_setting.png` | Existing games recoloured |
| `scoreboard_overlay.png`, `icons.png`, `glow.png`, `palette_fade.png` | Sections 2.2, 2.3, 3.2 and 1.1 |

**How they were made.** `console_run` and the core were built from 2c27980 in a temporary directory. Frames were dumped as slot
numbers with the light plane, then coloured. The scoreboard ran through the core with nine made-up scores, using a table per palette in
place of the unbuilt `palette_ui`. `glow.png` used `display.js` in headless Chromium. The block views used a copy of the block game's
`kernel_probe.cpp`, with moss, ferns and a jetty added on the same cells in all three columns. The moss layout was chosen from 60 seeds
to be visible in these views. In the game it will be placed by hand and by the rule in 7.1. Today's column has the look sheet's colours and textures.

**Not checked:** any of this in a built feature, anything on the ANS13, the published community carts, and the known palettes'
values against their sources.

## The user's decisions (2026-12-22)

"Mosskeep is fine as is, and yes use Cairnlight".
- The block game uses CAIRNLIGHT (`cart_palettes/block_game_palette.json`). DEEP WATER is dropped.
- Mosskeep keeps the console palette. No existing game is recoloured without asking.
- Defaults that stand, told to the user and not objected to: a game may change its colours while running; no console-wide palette setting; icons stay in the console palette; no colour-vision filter for now.
