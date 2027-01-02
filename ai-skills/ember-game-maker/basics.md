# What you need for most games

Read this instead of the whole `ember-language` and `ember-console` skills. Everything else: `node ember-kit.mjs docs WORDS` (several words are fine, best hit first).

## The shape of a game

```
// @cart.title: My Game
// @cart.shell: pocket
import "player.ember";

global score: i64 = 0;
global grid: i64[64];          // an array starts as zeros: no "= 0"

@entry
fn boot() -> i64 { seed(5); return 1; }    // once, at the start

@on_tick
fn tick() { /* 60 times a second: move, then draw */ }
```

Rules: `let` cannot change, `let mut` can. Conditions stand in parentheses: `if (a < b) { }`. Statements end with `;`. Whole numbers are `i64`; no text adding (draw the parts one after another: `text("SCORE "); num(score);`). Counting loop: `for (i in 0..10) { }`. A cast is `x as u8`. Each tick may do about 2,000,000 steps.

## The screen: 160 x 144, colours 0 to 15

| Call | Does |
|---|---|
| `cls(c)` | fill the screen with colour c |
| `color(c)` | the pen colour for the next shapes and text |
| `rect(x, y, w, h)` / `rectb(...)` | filled box / outline |
| `circ(x, y, r)` / `circb(x, y, r)` | filled circle / outline |
| `line(x0, y0, x1, y1)` | line |
| `pset(x, y, c)` / `pget(x, y)` | one pixel: set / read |
| `cursor(x, y)`, then `text("HI")`, `num(n)` | words and numbers (they move the cursor) |
| `spr(id, x, y, flags)` | sprite 0 to 63; flags 1 flip-x, 2 flip-y, 4 double |
| `camera(x, y)` | shift everything drawn after it |
| `palette(text)` | set the 16 colours (16 codes RRGGBB; the starter's `set_palette()` in `art.ember` shows one; `docs palette`) |
| `light(level)` | brightness 0 to 100 for what follows; `light(-1)` follows the backlight |

## Buttons and numbers

`btn(b)` held, `btnp(b)` just pressed. b: 0 Left, 1 Right, 2 Up, 3 Down, 4 A, 5 B, 6 Start, 7 Select.
`rnd(n)` a random number from 0 to n-1 (`seed(s)` makes it repeat). `abs_i64(x)`, `min_i64(a, b)`, `max_i64(a, b)`, `clamp_i64(x, lo, hi)`. `frame()` ticks since the start. `save(slot, v)` and `load(slot)` keep a number (slots 0 to 63) between runs.

## Sound (the parts in `ember-music`)

`music(r"""tune ...""")` plays a tune (returns 1, or 0 if rejected). `music_cue(tune, 0)` a short jingle on top. `voice(wave, vol)` then `tone(from_hz, to_hz, ms)` for a sound effect.

## Light and shaders (the parts in `ember-look`)

`@shader fn name(x: f32, y: f32) -> i64` draws a look per pixel; `shade(name)` runs it (at most 8 a tick). Copy one of the five looks from `ember-look` and change it.

## Finding a fault

`trace("text")` and `tracen(n)` write lines that `play` prints. `play game --watch "score,px"` reads globals at each picture. A FAULT line names file and line.
