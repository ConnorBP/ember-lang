---
name: ember-look
description: Give an Ember Pocket game a look, not just coloured boxes. Use when planning or improving how a game looks - sky, water, light round the player, mist, glow, heat, a night or a sunset - or when the picture is flat. Five ready looks (night sky with light, sunset over a city, water, heat and embers, mist) as files to take, with a picture of each, how a shader (@shader, lit, pget, before) is used cheaply, and a short list of what makes a 160 x 144 picture read well.
---

# The look of a game

A game made of plain rectangles on a black screen feels like a test. Decide the LOOK in the first minutes, with the idea: where is it (night, a city at dusk, water, a cave, a fog), and what is the light. Then take one of the five looks below as the background, and the sprites and shapes go on top of it.

## Five looks to take

Each is one file in `looks/` (next to this file, also in `.claude/skills/ember-look/looks/`), with a picture of it (`NAME.png`). Copy the file into `game/` (`looks.ember` or its own name), `import` it in main.ember, and call two functions: the palette once in `boot()`, the draw every tick BEFORE you draw the player and things (the look is the background; what you draw after it is on top).

| File | What it is | Call |
|---|---|---|
| `night.ember` | a night sky with stars, a moon, hills, and a pool of light round the player or a lamp | `night_palette();` / `night_draw(px, py);` |
| `sunset.ember` | sunset over a city: dithered sky, a sun, two rows of buildings with lit windows that slide with the camera | `sunset_palette();` / `sunset_draw(camera_x);` |
| `water.ember` | water seen at a slant: rolling waves, a path of glints under the sun, a horizon | `water_palette();` / `water_draw(scroll);` |
| `embers.ember` | heat and embers: a dark place, a glow from below, sparks that rise and cool (caves, forges, a last fire) | `embers_palette();` / `embers_draw(fire_0_to_100);` |
| `mist.ember` | mist over what you drew: far is pale, near is clear, a bank of fog drifts; it READS the picture (`pget`), so draw the world first, then `mist_draw(thickness_0_to_100);`, then the player's light and the words | `mist_palette();` / `mist_draw(60);` |

```ember
import "night.ember";
@entry fn boot() -> i64 { night_palette(); return 1; }
@on_tick fn tick() {
    move_player();
    night_draw(px, py);              // the background, with the light where the player is
    draw_player(); draw_hud();       // after it: on top
}
```

Rules for taking a look:
- The look's palette: colours 0 to 9 belong to the look; 10 to 15 are yours for sprites and words. To use your own colours, change the palette string in the look's `*_palette()` (keep 16 entries `rrggbb`, and `*n` after a colour makes it glow).
- The look draws the whole screen; one `shade` call of the 8 a tick may make. A full-screen shader costs about 0.3 to 1 ms on the handheld; if a look is heavy for your game write `@shader(2, 2)` (coarser pixels) above its shader function.
- The kit's `play` pictures show the shader (`ember_play` with `--shots`); its cost line counts the game's code and not the shader work, so keep a look to one full-screen `shade` and do not stack several.
- Change a look to fit the game: the colours, the numbers (how far the light reaches, how fast the mist drifts), one line of the shader. Do not paste a look in and leave it as it came: a game looks like itself when two or three numbers are its own.

## Writing your own shader

```ember
global t: f32 = 0.0;
@shader
fn sky(x: f32, y: f32) -> i64 {            // x, y: the pixel; the result: a palette colour 0..15 made with lit(colour, brightness 0..100)
    return lit(1 + (y / 48.0) as i64, 100);
}
@on_tick fn tick() { t += 0.02; shade(sky); /* draw the rest after */ }
```

Builtins in a shader: `lit(colour, brightness)` (brightness 0..100 is the console's light: 100 full, less is darker), `noise(x, y)` and `layers(n, noise(...))` (0..1 clouds and hills), `hash(a, b)` (0..65535 random, the same everywhere), `dither(x, y)` (an ordered threshold 0..1, for smooth gradients in 16 colours: `mix > dither(x, y)`), `sin`, `cos`, `length(vec2(a, b))`, `clamp`, `mix`, `smoothstep`, `frame()` (the tick), `pget(x, y)` (what you drew before, so a shader can fog or tint it), `before(x, y)` and `before_light(x, y)` (the last tick's picture: trails, glow that fades). Global variables (`t`) are read as they were when you called `shade`. No `while`; `for` has fixed bounds. Full list: `docs "shader"` or the `ember-console` skill, section 4.

Without a shader, the same idea with `light()`: `light(brightness)` before `rect`/`circ` dims what you draw next (the starter's forest is lit this way, and it is cheap).

## What makes a 160 x 144 picture read well

- Few colours, chosen as a set: a dark, a mid and a light of the main hue, one warm accent, one cold accent. `palette("rrggbb ...")` with 16 colours at boot; do not keep the default for the whole game.
- A background that is darker and calmer than the player and the things that matter. The eye goes to the brightest, most saturated thing: make it the player, the goal or the danger.
- Light has a source: a lamp, the sun, a fire. Things near it are bright, far ones dim (`light()` or `lit`). The light is what makes a flat picture look deep.
- Layers move at different speeds (far slow, near fast) when the camera moves: the sunset look does it.
- Outline or contrast: a player of colour 14 on a background that is also light disappears. Look at the picture at full size.
- Motion everywhere, a little: stars twinkle, water rolls, embers rise, the flame flickers. A still picture feels dead.
- Look at your pictures (`play --shots 1,60,120`), at title, play, danger and end, and ask "would I stop scrolling for this?".

`check` gives a hint when a game has no light or shader at all; it is a hint, not an error: a puzzle game may want a flat look. But decide it, do not forget it.

## A picture needs a PLACE

A pattern is not a picture. A noise or dither shader laid over the whole screen looks like camouflage: the player sees a texture and no world. Before you take a look, say where it is, in three things:

1. **A horizon or a ground.** The screen has an up and a down: sky above a line, ground below it (or water, a floor, a wall and a floor). The line sits about a third or a half of the way down, not at the edge.
2. **Something near and something far.** Far things are small, pale and slow (hills, stars, a tower); near things are large, dark or bright and fast (a fence, grass, the player). Two layers are enough; one is not.
3. **One thing that moves by itself**, with nobody touching anything: a flame, a boat, a cloud, a blinking window. The title and the first night need it most.

The pattern shader (noise, dither, waves) is the GROUND: it goes in the lower part of the picture, or in the sky as a faint texture, never over everything. `play` says so when the same kind of pattern covers 70 percent or more of the picture in every shot, and when the last picture is almost one colour. The first night is not an empty screen: it already has the place, the thing that moves, and the first thing the player must reach. Look at the `play` picture of the title, the first ten seconds and the end before you hand over.

## The ground: one word (looks/ground.ember)

The floor is the first thing a player sees and the first thing a small model skips. `looks/ground.ember` makes it one line: `ground_set(GROUND_SNOW, 7, 6, 5, 1);` in `boot()` (kind: `GROUND_SNOW`, `GROUND_WATER`, `GROUND_SAND`, `GROUND_GRASS`, `GROUND_STONE`, `GROUND_SKY`; then three colours of your own palette: A the base, B the shade, C the glint; then a speed 0 to 4) and `ground_draw(camera_x, camera_y);` first in the tick (the two numbers are how far the game has scrolled, 0 when it does not). Changing the theme later is one word and three colours, the game's drawing stays. The starter that `init` writes already uses it (the air between the trunks is the ground). Do not leave the floor flat: `check` and `publish` ask.

## A box of figures to start from (art/)

Drawing is where small games fall down: a fox that is a ball on legs, a ship that is a box with a sail. `art/` (next to this file, also in `.claude/skills/ember-look/art/`) holds twelve figures of our own, drawn with a dark outline and two or three tones and two or three frames each. They are NOT in your game until you copy them: copy `palette.ember` and the figures you want into `game/` and `import` them (`init` keeps the box out of the game).

| File | What | Size | Frames |
|---|---|---|---|
| `person.ember` | a person on foot | 16 x 16 | 3: stand, step, step |
| `runner.ember` | a four-legged animal running, side view | 24 x 16 | 3: reach, gather, stretch |
| `bird.ember` | a small bird | 16 x 16 | 3: wings up, level, down |
| `fish.ember` | a fish | 16 x 16 | 2: the tail flips |
| `sailboat.ember` | a sailing boat | 24 x 24 | 2: the sail fills, eases |
| `ship.ember` | a small ship with lit windows | 24 x 24 | 2: lit, dim |
| `car.ember` | a small car, side view | 24 x 16 | 2: the wheels turn |
| `robot.ember` | a small robot | 16 x 16 | 2: walk |
| `ghost.ember` | a ghost | 16 x 16 | 2: the hem waves |
| `tree.ember` | a round tree | 24 x 24 | 2: a leaf moves |
| `house.ember` | a house with a chimney | 24 x 24 | 2: a window lit, dark |
| `lamp.ember` | a street lamp | 16 x 24 | 2: bright, dim |

```ember
import "palette.ember";
import "runner.ember";
@entry fn boot() -> i64 { art_palette(); art_runner_load(0); return 1; }          // sprites 0, 1, 2
@on_tick fn tick() { cls(0); art_runner_draw(0, (frame() / 6) % 3, 60, 70, 0); }   // frame, x, y, flags (1 = face left)
```

- `art_palette()` sets the box's palette: 1 outline, 2 3 4 brown, 5 cream, 6 red, 7 yellow, 8 9 a blue, b skin, c d green, e f grey. The easy way when the game is made of these figures.
- With a look or a palette of your own, do not call it: set `art_map[n]` (the colour of YOUR palette that the figure's colour n is drawn with) before the `_load` calls: `art_map[3] = 12;`. Sprites ids are 0 to 63: give each figure its own `BASE` (runner 3 frames at 0, bird at 3, ...).
- Each file says in one sentence how to turn its figure into something else: ears and a fat tail make the runner a fox, a second mast makes the sailboat a ship, mapping 5 to 9 makes the ghost a water sprite.
- Draw your own in the same manner and you cannot go wrong: 16 to 24 pixels, an outline (colour 1) where the figure meets the ground, a light side (up and left) and a dark side (down and right) in its body colour, one accent (an eye, a window, a beak), and two or three frames that differ in the parts that move (legs, wings, tail, lights), not in the whole figure. A figure that is a box or a ball with a few marks is not drawn yet: give it a head, a limb or a tail that says what it is.
- `play` shows the hero big in the last cell of its sheet (the pair of globals `px,py` or the middle of the picture). Look at it.

## A title is more than a text box

`art/title.ember`: big lettering in two rows (3 times and 2 times the size), two tones, a shadow, centred, with an optional rule under it: `title_draw("GLASS", "HARBOUR", 22, 7, 3, 1);` (row one, row two, y, tone of row one, tone of row two, shadow colour). Put one picture between the lettering and the words "PRESS A": a figure from the box, the sun, the boat; the title is lettering plus a picture plus one line of what to press. The bundled palette makes row one yellow and row two orange.

## Words on the screen

- **How to play stands for the first seconds, or until it was done once, and goes.** A line of instructions that stays all game is noise; the HUD (score, lives, time) is the only text that stays. `play` says so when the same line is on the screen in every shot.
- **Text over a moving ground needs a plate or an outline**: a dark rect a little larger than the line, or the text drawn four times, one pixel up, down, left and right, in a dark colour before the light text. Letters on a moving sea or a scrolling field cannot be read. `play` says so when the ground runs through the letters.
- Text is small and plain: 3 x 5 letters in capitals, at most about 36 to a line, a light colour on a dark one.

## The hero is recognisable

The thing the player steers is the first thing they look for. It must be recognisable WITHOUT its name: a paper boat looks like a paper boat, not like an arrow. At least 16 pixels across (10 pixels is a mark, not a character), two or three tones (light side, dark side, one bright accent) and a shadow or a reflection under it so it sits in the place. Its colours must stand apart from the ground: if the ground is pale, the hero is dark with a light edge. Look at it four times its size: `node ember-kit.mjs play game --shots 30,120 --crop px,py` cuts 32 x 32 pixels around the place the two globals name and writes `crop-NNNNNN.png` at 4 times; open it and ask "what is this?". If you cannot say, draw it again.

## Not too dark

A night look is a mood, not a black picture. At least a third of the picture, and all of it where the player looks, must be lighter than the middle of the palette: the player, what they must hit or avoid, and the way ahead. Check it on a `play` picture, not in your head: if you can barely see the ground, so can the player. Raise the pool of light round the player, give the sea or ground a second lighter colour, or lift the darkest palette colour. `play` says "this picture is very dark" when the mean light of the last picture is low.
