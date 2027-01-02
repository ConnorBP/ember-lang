# Ember Window: writing a game

Ember Window is a second host for Ember games, next to the console (Ember Pocket). A game is one Ember source file. The host compiles it,
plays it 60 steps for every game second, and shows it in a browser page. The result of a run depends only on five things: the engine, the
source, the seed, the params and the recorded input. A page can send the log of a run to a server, and the server plays the same run again from the
log and gets the same results. Nothing in the game can look at the clock, the network or the page.

This page is for the person who writes the game, and it is all that person needs: the language in short is in section 10, the keys in 11, sound and
tunes in 12, mathematics in 13. How the engine is used from JavaScript is in the README and in the two `.d.mts` files beside it. (Names that begin with `window/`
or `docs/` are places in the engine's repository, for those who work on the engine.)

## 1. The three functions

```ember
@entry   fn setup() { }    // once, before step 1; sets the view, makes sprites and palette, may use rnd and the lists
@on_step fn tick()  { }    // required, exactly one; 60 times per game second; all rules, input and results are here
@on_draw fn paint() { }    // optional; once per frame that is shown; drawing only
```

- `@entry` and `@on_step` are the run. What they do to the globals is the state of the game.
- `@on_draw` is not part of the run. It may be called any number of times, or not at all (a server never calls it), and the run must not
  change because of it. See section 5 for what that means for lists.
- A function with one of these annotations takes no parameters and gives nothing back (an `@entry` may return a value that nobody reads).
- `@on_tick`, `@on_reload`, `@shader`, `@land`, `@far` and `@wake` are refused with a sentence that names the three above. A name that is
  nearly one of them (`@on_stp`) is refused with "did you mean @on_step".

A game that has no `@on_step`, or two, does not start.

## 2. A first game

Walk with the arrows, take ten coins. It has everything a game needs: something to set up, rules, a picture, a score and an end.

```ember
struct Coin { x: i64; y: i64; }
global px: i64 = 0;
global py: i64 = 0;
global score: i64 = 0;
global coins: Coin[..];

@entry fn setup() {
    view(320, 180, VIEW_FIT);
    sprite("..11..\n.1111.\n111111\n111111\n.1111.\n..11..", 1);
    for (let mut i: i64 = 0; i < 5; i += 1) { push(coins, Coin { x: rnd(280) - 140, y: rnd(150) - 75 }); }
}

@on_step fn tick() {
    if (key(KEY_LEFT))  { px -= 2; }
    if (key(KEY_RIGHT)) { px += 2; }
    if (key(KEY_UP))    { py -= 2; }
    if (key(KEY_DOWN))  { py += 2; }
    let mut i: i64 = 0;
    while (i < len(coins)) {
        let dx = coins[i].x - px;
        let dy = coins[i].y - py;
        if (dx * dx + dy * dy < 144) {
            remove_swap(coins, i);
            push(coins, Coin { x: rnd(280) - 140, y: rnd(150) - 75 });
            score += 1;
            beep(880, 60);
        } else {
            i += 1;
        }
    }
    result(0, score);
    if (score >= 10) { finish(1); }
}

@on_draw fn paint() {
    cls(0x203040ff);
    tint(0xffd040ff);
    for (c in coins) { spr(1, c.x, c.y, 0); }
    color(0xffffffff);
    rect(px - 5, py - 5, 10, 10);
    cursor(-155, -85);
    text("coins ");
    num(score);
}
```

## 3. Phases: which native may be called where

Every native looks at the phase when it runs and traps if it is called in the wrong one. A helper function, a function handle or a lambda
does not get around this. `E` is `@entry`, `S` is `@on_step`, `D` is `@on_draw`.

| Native | Phases | What it does |
|---|---|---|
| `rnd(n)`, `step()`, `trace(text)`, `tracen(n)` | E S D | `rnd(n)` is a whole number from 0 to n-1 (0 for n <= 0). `step()` counts steps (0 in `@entry`). `trace` is for the person testing; the first 8192 bytes since the page last asked (`takeTrace`) are kept, later lines are dropped. |
| `param(i)`, `params()` | E S D | The numbers that the page or server has given this run, the first is `param(0)`, and how many there are. The same for the whole run; `param` outside of them is a trap. Section 9a. |
| `view(w, h, mode)` | E | Once. Size 16 to 4096 each way, mode `VIEW_FIT` (a picture of this size, letterboxed) or `VIEW_EXPAND` (as big as the page). Without a call: 640 by 360, fit. |
| `sprite(rows, id)`, `image(name, id)`, `palette_set(i, rgba)` | E | `sprite` makes a picture from lines of text (one letter or digit per pixel, `.` is empty, 0 to 9 and a to f are the 16 colours of the table in section 4), id 0 to 255, up to 256 by 256 pixels. `image` names a picture of the page's own. `palette_set(0..15, 0xrrggbbaa)` changes a colour of the table. |
| `key(k)`, `keyp(k)`, `keyr(k)` | S | held, pressed in this step, released in this step. `KEY_A`, `KEY_SPACE`, `KEY_LEFT` and the others of section 11 are constants. |
| `mouse_x()`, `mouse_y()` | S | Place in 1/8 units from the middle of the view, x to the right, y down. |
| `mouse(b)`, `mousep(b)`, `mouser(b)`, `wheel()`, `mouse_in()`, `focused()` | S | Buttons `MOUSE_LEFT` ... `MOUSE_FORWARD`; the wheel in whole notches since the last step (up is positive); is the pointer inside the view; has the page focus. |
| `result(slot, value)`, `finish(reason)` | S | 16 slots (0 to 15), each a whole number of at most 2^53 - 1 in size; the last one written in the run counts. `finish` ends the run; only the first call in a step counts, the step is played to its end, and no step follows. A reason of 0 to 2147483647. |
| `voice(wave, volume)`, `tone(from, to, ms)`, `beep(hz, ms)`, `music(tune)`, `music_...` | E S | Sound: section 12. Nothing comes back to the game, so what a game does with sound never changes the run. A server plays no sound. |
| `alpha()`, `view_w()`, `view_h()` | D | `alpha()` is how far this frame lies between two steps (0 to 255, for smoothing movement; it is whatever the host passes to `ew_draw`). `view_w()` and `view_h()` are what is visible, in units: the view's own size in fit mode, in expand mode what the page shows (at least the view's size). |
| `cls`, `color`, `tint`, `unit`, `pen`, `rect`, `rectb`, `line`, `circ`, `circb`, `spr`, `scale`, `turn`, `camera`, `zoom`, `clip`, `noclip`, `cursor`, `textsize`, `text`, `num`, `numz`, `textw` | D | The draw list of section 4. |

A number outside what a native accepts (an id of 256, a result slot of 16, a view of 15 by 100, a second `view`) is a trap, not a clamp.
`key(k)` with a number that is no key is simply false.

`f64_bits` and `f32_bits` give one fixed pattern for every NaN, so that a game cannot tell which NaN the browser made.

A game's own function with the name of a native replaces it. A game's own `const KEY_A: i64 = ...` replaces the constant. The constants of
the keys, mouse buttons, `VIEW_*` and `FLIP_*` are put in front of the source only when the source uses them.

## 4. Drawing

Places and sizes are whole numbers in units. The view's middle is (0, 0), x goes right, y goes down. `unit(n)` (default 1) divides every
place and size by n afterwards, so `unit(10)` makes one place 1/10 of a view unit (use it for fixed-point games). `camera(x, y)` and
`zoom(z)` (256 is 1) move and scale what follows. A colour is `0xrrggbbaa`. Later commands cover earlier ones.

- `cls(c)` fills everything. `rect(x, y, w, h)` has its top left corner at x, y. `rectb` is the outline, `pen(t)` its thickness (and the
  line's). `line(x0, y0, x1, y1)`. `circ(x, y, r)` and `circb`.
- `spr(id, x, y, flags)` draws sprite `id` with x, y at its middle; flags `FLIP_X`, `FLIP_Y`. `scale(sx, sy)` (256 is 1) is the size of one
  sprite pixel, `turn(t)` turns a quarter turn per 1024. `tint(c)` multiplies every pixel.
- `cursor(x, y)`, `textsize(s)`, `text(t)`, `num(n)`, `numz(n, digits)` write in the built-in 3 by 5 font (`ew_font`), one command per line.
  `textw(t)` is a width in places at the current size.
- `clip(x, y, w, h)` shows only that part until `noclip()`.
- `color`, `tint`, `unit`, `pen`, `scale`, `turn`, `camera`, `zoom`, `cursor`, `textsize` and the clip start afresh with every `@on_draw`:
  1, (0, 0), 256, white, white, (256, 256), 0, 1, (0, 0), 1, none.
- The sixteen colours of `sprite` before a `palette_set` (dark blues to white, embers, one blue):

  | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
  |---|---|---|---|---|---|---|---|
  | `0b0e14` | `151b27` | `212a3a` | `323e53` | `4b5a70` | `71819a` | `a5b2c4` | `dde5ee` |

  | 8 | 9 | a | b | c | d | e | f |
  |---|---|---|---|---|---|---|---|
  | `3e1316` | `8e1d19` | `d4401c` | `f47b1b` | `ffb53d` | `ffe38b` | `fff8e7` | `4b9bc9` |

- A shape of width, height or radius 0 or less, an empty text, and `spr` of an id that nothing was put in make no command. A list holds up
  to 262,144 words; a command that does not fit is dropped (and counted, `ew_draw_cut`), never a trap.
- Each draw command costs 4 units of work (section 7).

## 5. What `@on_draw` may do with data

A frame must never change the run. Before `@on_draw` the host saves the globals and the memory of all lists and maps, and puts them
back afterwards, also after a trap. `rnd` in `@on_draw` has a stream of its own. So:

| In `@on_draw` | Result |
|---|---|
| `g = 5` for a global, `a[i] = v` for an array, `s.f = v` for a field, any read | works, put back afterwards |
| `xs[i] = v` on a list, `m[k] = v` or `m[k] += 1` or `m[k].f = v` for a key that is in the map, `for (x in xs)`, `len`, `get` | works, put back afterwards |
| `push`, `pop`, `insert`, `remove`, `remove_swap`, `clear`, `resize`, `reserve`, `xs = ys` | trap |
| `m[k] = v` for a key that is not there, `remove(m, k)`, a text as the value of a map | trap |
| a local `let l: T[..]` or `map[K]V` | trap |
| arrays and bounded lists `T[..N]` | work, put back |

A trap in `@on_draw` is not a trap of the run: that frame has an empty picture, `ew_diag` has a `draw` line, and the run goes on exactly as
if the frame had not been asked for.

## 6. The run, the log and the state hash

- A run ends by `finish(reason)` (status `FINISHED`), a trap in `@entry` or `@on_step` (the run is invalid, `TRAPPED`), a limit (steps,
  log bytes, work), or by the host stopping it. Only a finished run has a valid result: the 16 slots and the reason.
- The log is the seed, the params, the limits and one input record per step, kept compactly (identical steps are counted, the mouse is written as
  differences). The server plays the game again from the log (`ew_replay`) and gets a reason (0 for a valid finished run) and the result.
  It never believes a result or a hash that the page sent.
- The state hash is `ew1:` and 16 digits, taken over the globals by type (not by memory) and the step, the results, the view, the last
  input and, when there are any, the params. It is for finding differences between two engines, not for secrets.
- What a run cannot know: the time, the screen, other runs, whether there was a frame or a sound. A game that wants a clock counts steps.

## 7. Limits

Defaults are in `kDefaultLimits`, ranges in `kLeastLimits` and `kMostLimits` of the header; a value outside its range means the run does not
start. They are: steps, log bytes, work for `@entry`, a step, a draw, the whole run, and the depth of calls (at most 512). Work is counted
in units (the interpreter's own measure); a step that uses more than its work is a trap, and a run that has used the work of the whole run
ends with status `WORK_LIMIT`, unless `finish` was called in that same step. Also: source at most 1 MiB, globals at most 1 MiB, all lists
and maps together at most 16 MiB, at most 50 lines of diagnostics, and a source that has too many names that do not exist is stopped with
"too many unknown names" instead of listing them all.

## 8. Diagnostics

A source that does not compile has status `NOT_STARTED` and `ew_diag` lines `kind TAB line TAB column TAB text` with kind `lex`, `parse`,
`sema`, `load` (the host's own checks: size, annotations, signatures, limits), `trap`, `draw` or `internal`. Tabs and line ends inside the
text are spaces.

## 9. Testing a game

With the six files and Node, without a browser: play some steps with an input of your own, look at the results, play the log again.

```js
import { readFile } from 'node:fs/promises';
import { createEngine, KEYS, STATUS } from './ember_window.mjs';

const engine = await createEngine({ module: await WebAssembly.compile(await readFile('ember_window.wasm')) });
const source = await readFile('game.ember', 'utf8'), seed = 7;
const run = engine.start({ source, seed });                                  // and params: [...] for a game that has some; throws with diagnostics when it does not compile
for (let i = 0; i < 600 && run.status() === STATUS.RUNNING; i++) run.step({ keys: i % 60 < 30 ? [KEYS.ArrowRight] : [], focused: true });
console.log(run.steps(), run.results(), run.takeTrace(), run.diagnostics());  // trace() is the game's way to print something
console.log(engine.replay({ source, seed, log: run.takeLog() }).reasonName);  // OK, or NOT_FINISHED when 600 steps were not enough
```

`run.step` never throws because of the input; it answers `STATUS.BAD_INPUT` (-2) and plays nothing when a value does not belong into a record. `keys` takes the numbers
of `KEYS`, which has the browser's names (`KeyboardEvent.code`): `KEYS.KeyW`, `KEYS.Space`.

In the engine's repository, `ew_core_test <window dir> --run game.ember [steps [seed]]` plays a game natively and prints status, hash, results, diagnostics and a first frame;
`--bench game.ember [steps]` prints milliseconds per step.

## 9a. Params: one game, many rooms

What is different from run to run and is not chance comes from outside: the page and the server give the engine a list of whole numbers (`params`, see the README), and the game reads them where it likes.
The source stays the same, so a game compiled ahead of time plays every room.

```ember
// params: 0 how many enemies, 1 how strong, 2 hearts of the player
struct Foe { x: i64; hp: i64; }
global foes: Foe[..];
global hearts: i64 = 3;              // (not `= param(2)`: a first value is worked out when the game is compiled, before there is a run)

fn number(i: i64, otherwise: i64) -> i64 { return i < params() ? param(i) : otherwise; }      // for a game that is also tried without a list

@entry fn setup() {
    hearts = number(2, hearts);
    for (i in 0..number(0, 5)) { push(foes, Foe { x: rnd(600) - 300, hp: number(1, 1) }); }
}
@on_step fn tick() {
    if (keyp(KEY_X) && len(foes) > 0) {
        let last = len(foes) - 1;
        foes[last].hp -= 1;
        if (foes[last].hp <= 0) { remove(foes, last); }
    }
    result(0, hearts);
    if (len(foes) == 0) { finish(1); }
}
@on_draw fn paint() { cls(0x101820ff); cursor(-60, 0); num(len(foes)); text(" of "); num(number(0, 5)); }
```

- They are whole numbers of 64 bits, at most 4096. What is no number (a name, a choice) is given as the number of something the game knows: `param(3)` picks from a `const` table or an `enum`.
- `param(i)` with an `i` below 0 or beyond the list stops the run: "param(3): the run has 3 params, numbers 0 to 2". Ask for what you need at the start: `assert(params() == 21, "a room has 21 numbers");`.
- A player can see them, in the page and in the log. Decide hidden things with `rnd`, or on the server after the run.

## 10. The language in short

Ember looks like C or Rust, without pointers and without surprises: types are fixed when the game is compiled, nothing is converted without being asked, and what goes wrong
(an index outside, a division by zero, a missing key) stops the run with a line and a sentence instead of going on.

```ember
const SPEED: i64 = 16;               // known when it is compiled
enum Mood : u8 { calm, angry }
struct Foe { x: i64; y: i64; hp: i64; mood: Mood; }

global foes: Foe[..];                // a list that grows, empty at first; all lists and maps of a run may use 16 MiB
global last: i64[..8];               // a list of at most 8
global grid: i64[64];                // always 64 numbers, 0 at first
global table: i64[4] = [1, 2, 4, 8];
global seen: map[i64]i64;            // a map: whole number -> whole number
global angle: f64 = 0.0;
global alarm: bool = false;

fn near(f: Foe, x: i64, y: i64, d: i64) -> bool {
    let dx = f.x - x;                // `let` does not change any more, its type is worked out
    let dy = f.y - y;
    return dx * dx + dy * dy < d * d;
}

@entry fn setup() {
    for (i in 0..5) { push(foes, Foe { x: i * 10, y: rnd(100), hp: 3, mood: Mood::calm }); }    // 0, 1, 2, 3, 4
}

@on_step fn tick() {
    let mut i = 0;                   // `let mut` may change
    while (i < len(foes)) {
        if (near(foes[i], 0, 0, 30)) { foes[i].hp -= 1; foes[i].mood = Mood::angry; }
        if (foes[i].hp <= 0) { remove_swap(foes, i); } else { i += 1; }        // the last one takes its place: do not count on
    }
    let mut sum = 0;
    for (f in foes) { sum += f.hp; }                                            // f is a copy
    let kind = step() % 3;
    let before = get(seen, kind, 0);                                            // 0 when the key is not there; seen[kind] would trap
    seen[kind] = before + 1;
    if (has(seen, 9)) { remove(seen, 9); }
    switch (kind) {
        case 0: grid[0] = sum; break;
        case 1 | 2: grid[1] = table[kind]; break;
        default: break;
    }
    angle += 0.05;
    alarm = sum > 10 && !alarm;
    let swing = (sin_f64(angle) * 100.0) as i64;                                // a float becomes a whole number only when it is asked to
    result(0, alarm ? swing : -swing);
}
```

- **Numbers.** `i64` is the type of everything a native takes or gives. `i8` `i16` `i32` `u8` `u16` `u32` `u64` are there for storage, `f32` (`1.5f`) and `f64` (`1.5`) for fractions.
  Two different types in one sum are an error: write `x as f64`. A division of whole numbers cuts toward zero (`-7 / 2` is `-3`, `-7 % 3` is `-1`); too large numbers wrap round.
  Numbers may be written `0xff`. For rules prefer whole numbers in small units, eighths say, as the mouse has them.
- **Conditions** are `bool` and nothing else: `if (count != 0)`, never `if (count)`. `&&`, `||`, `!`, `a ? b : c`. The brackets round a condition and the braces round a body have to be there.
- **Loops:** `while`, `for (let mut i: i64 = 0; i < n; i += 1)`, `for (i in 0..n)`, `for (x in list)`, `for (k, v in map)`; `break`, `continue`.
- **Lists:** `push(xs, v)`, `pop(xs)`, `insert(xs, i, v)`, `remove(xs, i)` (the rest moves up), `remove_swap(xs, i)` (quick, changes the order), `clear(xs)`, `len(xs)`. Give a list to a
  function as `fn f(xs: Foe[..])`: it is the caller's. There are no lists in lists; a struct with a `T[..N]` in it may be in a list.
- `xs[i] = f();` is refused, because `f` might move the list: `let v = f(); xs[i] = v;`.
- **Maps:** `m[k] = v` adds or changes; `m[k]`, `m[k] += 1` and `m[k].f` need the key and trap without it; `get(m, k, instead)`, `has(m, k)`, `remove(m, k)`.
- **Text:** `"score "` where a native wants one; `r"""..."""` over several lines, taken as it stands. There is no text to put together: write `text("score "); num(score);`. Two texts are
  compared by their letters: `==`, `!=`, and `<`, `<=`, `>`, `>=` as in a dictionary of bytes (`"Z" < "a"`, `"app" < "apple"`). Two other views are never compared as a whole.
- **Structs** are values: an assignment, a parameter and `for (f in foes)` copy. To change one in a list, write to `foes[i].hp`.
- **Not in a game that is compiled ahead of time** (README, "Compiled ahead of time"): `try`, `catch`, `throw`, lambdas, and, in a game that throws, `defer` in a block that also calls a function. The interpreter has them.
- **Not there:** classes, pointers, `new`, files, time, threads. One file is the whole game. (`global` and `struct` may stand in any order, before or after they are used.)

## 11. Keys

By place on the keyboard, not by letter: `KEY_W` is the key above `KEY_S` on every layout, also where it writes a z. On the page's side the names are those of
`KeyboardEvent.code` (`KEYS.KeyW` in JavaScript).

| Keys | Constants |
|---|---|
| Letters | `KEY_A`, `KEY_B`, `KEY_C`, `KEY_D`, `KEY_E`, `KEY_F`, `KEY_G`, `KEY_H`, `KEY_I`, `KEY_J`, `KEY_K`, `KEY_L`, `KEY_M`, `KEY_N`, `KEY_O`, `KEY_P`, `KEY_Q`, `KEY_R`, `KEY_S`, `KEY_T`, `KEY_U`, `KEY_V`, `KEY_W`, `KEY_X`, `KEY_Y`, `KEY_Z` |
| Digits | `KEY_0`, `KEY_1`, `KEY_2`, `KEY_3`, `KEY_4`, `KEY_5`, `KEY_6`, `KEY_7`, `KEY_8`, `KEY_9` |
| Arrows and paging | `KEY_INSERT`, `KEY_HOME`, `KEY_PAGE_UP`, `KEY_DELETE`, `KEY_END`, `KEY_PAGE_DOWN`, `KEY_RIGHT`, `KEY_LEFT`, `KEY_DOWN`, `KEY_UP` |
| Modifiers | `KEY_CAPS_LOCK`, `KEY_CONTROL_LEFT`, `KEY_SHIFT_LEFT`, `KEY_ALT_LEFT`, `KEY_CONTROL_RIGHT`, `KEY_SHIFT_RIGHT`, `KEY_ALT_RIGHT` |
| Number pad | `KEY_PAD_DIVIDE`, `KEY_PAD_MULTIPLY`, `KEY_PAD_SUBTRACT`, `KEY_PAD_ADD`, `KEY_PAD_ENTER`, `KEY_PAD_1`, `KEY_PAD_2`, `KEY_PAD_3`, `KEY_PAD_4`, `KEY_PAD_5`, `KEY_PAD_6`, `KEY_PAD_7`, `KEY_PAD_8`, `KEY_PAD_9`, `KEY_PAD_0`, `KEY_PAD_DECIMAL` |
| The others | `KEY_ENTER`, `KEY_ESCAPE`, `KEY_BACKSPACE`, `KEY_SPACE`, `KEY_MINUS`, `KEY_EQUAL`, `KEY_BRACKET_LEFT`, `KEY_BRACKET_RIGHT`, `KEY_BACKSLASH`, `KEY_SEMICOLON`, `KEY_QUOTE`, `KEY_BACKQUOTE`, `KEY_COMMA`, `KEY_PERIOD`, `KEY_SLASH`, `KEY_INTL_BACKSLASH` |

Tab, F1 to F12, Print and the Meta (Windows, Command) keys belong to the browser and have no number. For "run" or "crouch" take Shift: with Ctrl or Alt held the browser's own
shortcuts work, and some, like Ctrl + W, close the page. Buttons: `MOUSE_LEFT`, `MOUSE_RIGHT`, `MOUSE_MIDDLE`, `MOUSE_BACK`, `MOUSE_FORWARD`.

## 12. Sound

- `voice(wave, volume)` chooses the sound of what follows: wave 0 square, 1 pulse, 2 triangle, 3 saw, 4 noise; volume 0 to 15 (at first 0 and 8).
- `tone(from, to, ms)` slides from one pitch to another (20 to 20000 Hz) in 1 to 2000 ms. `beep(hz, ms)` stays on one. At most 32 a step, 8 sound at once.
- `music(tune)` plays a text and repeats it. One that cannot be read is a `warn` line in the diagnostics that begins with `music:`, and nothing changes. The same tune again goes on where it is.

```ember
fn start_music() {
    music(r"""tune theme tps 8 key D mode dorian lead pulse 7 bass triangle 10
lead   0...2.4.6...4.2.|3...4.6.4...----
bass   r.......f...o.--|r.......t...f.--
arp    3...----3...----|3...----2...----
drums  5...4.2.1...4.2.|5...4.2.1.1.4.2.
chords 03
section storm tps 6 mode phrygian lead saw 7
lead   0.1.3.4.7.4.3.1.|4.3.1.0.1.3.4.--
""");
}
@entry fn setup() { start_music(); }
@on_step fn tick() {
    if (mousep(MOUSE_LEFT)) { voice(1, 9); tone(1500, 500, 60); }      // a shot
    if (keyp(KEY_X)) { voice(4, 12); tone(900, 60, 400); music_duck(400); }
    if (step() == 600) { music_section("storm", 1); }                  // at the next bar
}
```

The first line is `tune NAME` and settings: `tps` 2 to 30 (steps of the game a sixteenth, 8 is 112 beats a minute), `key` C to B with `#`, `mode` major, dorian, phrygian, lydian,
mixolydian, minor, pentatonic, minor_pentatonic, `lead`, `bass` and `pad` with a wave (square, pulse, triangle, saw) and a volume, `glide` in ms. Then a line for each lane, 16 signs a bar, `|`
between bars; `.` holds, `-` is silent:

| Lane | Signs |
|---|---|
| `lead` | `0` to `9`, `a` to `e`: degrees of the scale, 7 is an octave up; `~` as the last sign of a note slides into the next |
| `bass` | `r` root, `t` third, `f` fifth, `o` octave of the bar's chord |
| `arp` | `2`, `3`, `4`: the chord's notes in turn, that many steps of the game each |
| `drums` | the sum of 1 kick, 2 snare, 4 hi-hat |
| `pad` | `0` to `6` or `c`: a held chord |
| `chords` | one degree `0` to `6` a bar; has to be there and says how many bars there are (1 to 8) |

After them up to four `section NAME` with settings and lanes of their own, and `order main:4 storm:2`. While it plays: `music_volume(0..15)`, `music_lane(lane, 0..15)` (0 lead, 1 bass, 2 arp, 3 drums,
4 pad, -1 all), `music_tempo(tps)`, `music_transpose(semitones, mode)` (mode -1 keeps it), `music_section(name, at_the_next_bar)`, `music_duck(ms)`, `music_pause(1 or 0)`, `music_stop()`,
`music_queue(tune)` (the next tune, at the next bar), `music_cue(tune, at_the_next_bar)` (once, then the old one goes on), `music_vary(lane, every, bars, mode)` (changes a lane every so many
bars), `music_filter(lane, hz, resonance)` (needs the console's filter modules on the page, see `filterModules`).

## 13. Mathematics

- Whole numbers: `abs_i64`, `min_i64`, `max_i64`, `clamp_i64(v, least, most)`, `sign_i64`.
- `f64`: `sqrt_f64`, `sin_f64`, `cos_f64`, `tan_f64`, `asin_f64`, `acos_f64`, `atan_f64`, `atan2_f64(y, x)`, `exp_f64`, `log_f64`, `log2_f64`, `log10_f64`, `pow_f64`, `hypot_f64`, `fmod_f64`, `floor_f64`,
  `ceil_f64`, `round_f64`, `trunc_f64`, `abs_f64`, `min_f64`, `max_f64`, `clamp_f64`, `lerp_f64(a, b, t)`. Angles are radians; `turn` takes 4096 for a full circle.
- `f32`: `sqrt`, `sin`, `cos`, `tan`, `atan`, `atan2`, `exp`, `log`, `pow`, `fmod`, `floor`, `ceil`, `abs`, `round`, `min_f32`, `max_f32`, `clamp_f32`, `lerp_f32`.

They are part of the engine file, so page and server get the same bits as long as both use the same `ember_window.wasm`. (Another build, or the native engine, may round a sine
differently in the last place.)
