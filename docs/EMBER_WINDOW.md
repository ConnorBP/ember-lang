# Ember Window: writing a game

Ember Window is a second host for Ember games, next to the console (Ember Pocket). A game is one Ember source file. The host compiles it,
plays it 60 steps for every game second, and shows it in a browser page. The result of a run depends only on four things: the engine, the
source, the seed and the recorded input. A page can send the log of a run to a server, and the server plays the same run again from the
log and gets the same results. Nothing in the game can look at the clock, the network or the page.

This page is for the person who writes the game. How the module is built and used from JavaScript is in `window/README.md`
and `window/web/*.d.ts`; the exact numbers, the log and the draw list are in `window/core/ember_window.hpp`.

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

`window/tests/native/first_game.ember` is this file. It is also played by the native tests.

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
| `view(w, h, mode)` | E | Once. Size 16 to 4096 each way, mode `VIEW_FIT` (a picture of this size, letterboxed) or `VIEW_EXPAND` (as big as the page). Without a call: 640 by 360, fit. |
| `sprite(rows, id)`, `image(name, id)`, `palette_set(i, rgba)` | E | `sprite` makes a picture from lines of text (one letter or digit per pixel, `.` is empty, 0 to 9 and a to f are the 16 palette entries), id 0 to 255, up to 256 by 256 pixels. `image` names a picture of the page's own. `palette_set(0..15, 0xrrggbbaa)`. |
| `key(k)`, `keyp(k)`, `keyr(k)` | S | held, pressed in this step, released in this step. `KEY_A`, `KEY_SPACE`, `KEY_LEFT` and the others of `EW_KEY_LIST` in the header are constants. |
| `mouse_x()`, `mouse_y()` | S | Place in 1/8 units from the middle of the view, x to the right, y down. |
| `mouse(b)`, `mousep(b)`, `mouser(b)`, `wheel()`, `mouse_in()`, `focused()` | S | Buttons `MOUSE_LEFT` ... `MOUSE_FORWARD`; the wheel in whole notches since the last step (up is positive); is the pointer inside the view; has the page focus. |
| `result(slot, value)`, `finish(reason)` | S | 16 slots (0 to 15), each a whole number of at most 2^53 - 1 in size; the last one written in the run counts. `finish` ends the run; only the first call in a step counts, the step is played to its end, and no step follows. A reason of 0 to 2147483647. |
| `voice`, `tone`, `beep`, `music*` | E S | Sound. Nothing comes back to the game, so what a game does with sound never changes the run. A server plays no sound. |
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
- The log is the seed, the limits and one input record per step, kept compactly (identical steps are counted, the mouse is written as
  differences). The server plays the game again from the log (`ew_replay`) and gets a reason (0 for a valid finished run) and the result.
  It never believes a result or a hash that the page sent.
- The state hash is `ew1:` and 16 digits, taken over the globals by type (not by memory) and the step, the results, the view and the last
  input. It is for finding differences between two engines, not for secrets.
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

## 9. Testing a game on your own machine

`ew_core_test <window dir> --run game.ember [steps [seed]]` plays a game for some steps and prints status, hash, results, diagnostics and
a first frame. `ew_core_test <window dir> --bench game.ember [steps]` prints milliseconds per step. The whole suite is `ctest -R window_core`
in a build of `window/CMakeLists.txt`. The same checks run against the built `.wasm` with `node window/tests/native/wasm_check.mjs
ember_window.wasm window`.
