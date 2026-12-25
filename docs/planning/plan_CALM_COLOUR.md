# Calm: limiting colour flicker (the colour guard)

Status: built 2026-12-24 on `feat/calm-and-moderation`. Web: `web/console/render.js` (`createColourGuard`). Native:
`ColourGuard` in `console/display/display_core.{hpp,cpp}`. The two are twins; the vectors in
`console/tests/display_native_vectors.json` make them agree.

## 1. The problem

Calm's brightness limiter looks at the mean light of the whole picture. A cart that alternates `cls(red slot)` and
`cls(green slot)` every frame, with a red and a green of the same light (255,0,0 and 0,139,0 are both 0.21 in the
limiter's gamma-2 light), flips the whole screen every frame and the limiter sees no rise at all.

## 2. What the standards say

Read on 2026-12-24 (W3C pages, fetched, quoted exactly where in quotation marks):

- WCAG 2.1 and 2.2, SC 2.3.1 "Three Flashes or Below Threshold": "Web pages do not contain anything that flashes more
  than three times in any one second period", or the flash is below the general flash and red flash thresholds.
- The thresholds (WCAG 2.1 glossary): content passes if "there are no more than three general flashes and / or no more
  than three red flashes within any one-second period", or if the flashing "occupies no more than a total of .006
  steradians within any 10 degree visual field" ("25% of any 10 degree visual field on the screen").
- General flash (Understanding 2.3.1, 2.2): "a pair of opposing changes in relative luminance of 10% or more" where "the
  relative luminance of the darker image is below 0.80".
- Red flash: "any pair of opposing transitions involving a saturated red". WCAG 2.2 defines saturated red as a state
  with R/(R+G+B) greater than or equal to 0.8, and the two states of a pair differ by more than 0.2 in the CIE 1976 UCS
  chromaticity diagram (sqrt of du'^2 + dv'^2).
- Pixel equivalent: a 341 x 256 pixel rectangle on a 1024 x 768 screen "is a good estimate of a 10 degree visual field".
- Not verified here: the broadcast guidance (Ofcom, Harding test) is said to use about a quarter of the screen and the
  same three flashes a second; the Ofcom text itself was not reached by the search, so no figure from it is used.

A flash is a PAIR of opposing transitions, so "more than three flashes a second" means more than six transitions, that
is more than six reversals (a reversal = a transition that goes back against the one before it).

## 3. The design

The picture is cut into 20 x 18 cells of 8 x 8 pixels. For each cell the guard keeps the sum of 64 pixels of the three
colour channels, each pixel as a 7 bit gamma value (0..127), so a cell sum is 0..8128 per channel. Integers only (the
same code runs on both hosts; no floating point).

- A cell has MOVED when a channel of its sum is at least 1536 (24/127, about 19% of the range) away from its anchor.
  The anchor is the cell's sum when it last moved. The step is above Calm's own palette slew (16/255 a frame, 512 in
  these units), so a fade or a slew is a stream of small steps that add up to one transition in one direction, never to a
  reversal. A move whose direction has a negative dot product with the cell's last move is a REVERSAL.
- Saturated red: with light = value squared, a state is a saturated red when 5R >= 4(R+G+B) (R/(R+G+B) >= 0.8, no
  division). A move counts as a red move, at half the step (768), when one state is a saturated red and the other is
  clearly not red (5R < 3(R+G+B)); this is the integer stand-in for WCAG's "more than 0.2 in u'v'" (a red and a green or
  blue are far apart in u'v', a red and a darker red are not). Black has no chromaticity: red to black is caught by the
  general step.
- LARGE: at least 1/8 of the cells (45 of 360) reverse in the same picture.
- BUDGET: at most 6 allowed reversal pictures in any 60 cart frames (three flashes a second), and at most 4 of the pictures
  where at least 1/8 of the cells reverse through a saturated red (two flashes a second: red is the worst case, so Calm is
  stricter there than the standard's equal limit; this is a choice, see 6).
- HOLD: a LARGE picture that would be one too many is NOT adopted. The screen keeps the last allowed picture (the model
  returns "not drawn"). Anchors and directions follow only pictures that are shown, so the picture is compared with what
  the player sees. A picture that is not large is always shown, also while others are held, if it is not a hold.
- CLOCK: 60 cart frames, not display refreshes. The loops tell the guard how many cart ticks ran (`renderer.clock(steps)`
  in `app.js`, `model.clock(steps)` in `pocket_sdl.cpp`), also on turns that draw nothing, so a cart that changes colour
  once a second is never seen as changing every frame, on a 60 or 120 Hz display.
- RESET: a launch, Reset, reboot (`sync_palette` with snap), a cart switch (`forgive`) and Calm on or off forget the
  history; the next picture is the reference.
- Calm off costs nothing and changes no byte: the guard is not called and the clock only adds a number.

### 3.1 How 1/8 of the screen was chosen, and where it is weak

The standard's area is 25% of a 10 degree field. A 10 degree field is about 341 x 256 pixels of a 1024 x 768 screen
(21,824 of 786,432 pixels, 2.8% of that screen), but the cart screen is shown at 4 to 5 times (640 to 800 px wide) and on
the handheld at 640 x 480 from about 30 cm, where 10 degrees is most of the width. A 10 degree field is therefore
between about half of the cart screen and nearly all of it, and 25% of that is 12% to 25% of the cart screen. 1/8 (12.5%)
is the cautious end. It is weaker on a very large monitor viewed from a short distance, where 10 degrees is a small
part of the cart screen and a smaller patch would already pass the standard's area; a patch of 1/16 of the screen that
strobes red and green is not limited. It is also not a 10 degree window searched anywhere: it counts cells anywhere on
the screen, which makes it stricter for spread-out changes and the same for one block.

### 3.2 Paths

| Path | Covered |
|---|---|
| Web GL, CPU framebuffer | yes (`draw()` gate before the picture is adopted) |
| Web 2D fallback (`draw2d`) | yes (same gate) |
| Light plane | yes (each pixel at its own level, a 101 x 16 table) |
| Web `@shader` frames | implemented (the picture is read back for the limiter already and the gate holds it), NOT tested: no test in the repository drives a shader frame under Calm. Known gap: the GPU textures already carry the new picture when it is held, so a redraw forced during a hold (a resize, a ladder step) shows it |
| Native GL, CPU picture | yes (`ScreenModel::draw`) |
| Native `@shader` frames | with `--calm` the picture is read back and goes through `model.draw`: implemented, NOT tested. Without Calm nothing is looked at, as before |
| Native without GL (`!use_gl`) with `--calm` | goes through `model.draw` like the GL path (same gate); without Calm there is no limiter at all |
| A host that never calls `clock()` | each `draw()` counts as one cart frame (so the guard cannot hold for ever) |
| A palette swung back and forth faster than the 16-frame fade | NOT covered: the palette slew limits the step, the guard only looks at pictures that change. Open in TODO.md |
| Flashing of a small area, fine detail | not covered (by design) |

## 4. Cost

One pass over the 23,040 index bytes (a table lookup and add per pixel, eight at a time into one 32 bit word of three
10 bit fields), then 360 cells compared. It runs only when the picture changed and Calm is on. Measured on the host
(x86-64, g++ -O2, a busy machine, random pictures, 3000 each): 0.010 to 0.018 ms a picture without a light plane and about
0.022 to 0.037 ms with one (worst single picture was a scheduler hiccup, 4 ms, in both).  The handheld (RK3326, A35) cannot be reached from here: the figure for the device is
UNMEASURED; the A35 is several times slower than this host, so the guess is 0.1 to 0.2 ms a picture that changed, which is AT the
0.2 ms limit, not safely under it; only a `PERF` run on the device settles it. Calm is off by default.

## 5. Tests

- `console/tests/display_lut_test.cjs` (web gate, `check_console_web.sh`): the meaning of the guard (flip every frame
  held, red budget 4 and general budget 6, slow flips not held, area under and over 1/8, dither, fade, light plane,
  reset, clock, `EP.Render` with Calm on and off).
- `tools/display/gen_native_display.cjs` makes ten `colour_flip_*` sessions from `render.js`; `pocket_display_test`
  (ctest `pocket_display`, run in the Linux job of `ci.yml`) replays them on `ScreenModel` and must agree on every draw
  result and every call to the sink. `display_native_gen` (also in CI) fails when the vectors are stale.
- Each of the two checks was seen to fail with one constant changed on one side only.
- `tools/calm/flash_scan.cjs`: the scan of the bundled carts (section 6).

## 6. The bundled carts (first look)

`node tools/calm/flash_scan.cjs . web/console/ember_console.js 900 [cart,...]` runs each of the 27 bundled carts on the web
module for 900 frames (15 s) twice (no input; a deterministic button presser). Every cart frame it reads the cart's
display block as `app.js` does (backlight level and light plane), feeds the real `EP.Render` with Calm on (a pipe that
only counts) and reads how many pictures Calm held back, and measures the same pictures with the guard's detector
without holding anything (the most reversals over at least 1/8 of the screen in any 60 frames). Result of 2026-12-24:

- ONE bundled cart flashes faster than three times a second without Calm: `cinder_run`, 7 reversals in a second (3 of
  them through a saturated red), with its light and backlight in play (its first scan without the light plane showed 6).
  With Calm on the guard held 23 of its pictures in the first 300 frames; the cart's colour and light changes beyond the
  allowance are not shown. This is the one honest game that looks different with Calm on, and the reason is that it
  flickers; whether the flicker is intended (a torch, a hit flash) was not looked at. The owner may want to calm the
  cart itself.
- All other carts: not held at all (0 pictures in 15 s), identical with Calm on as far as the guard goes (the brightness
  limiter and the palette fade are untouched). Closest to the line: `lantern_wall`, `steamworks`, `sunward`, `warmlings`
  5 reversals a second, `cairnlight` and `homefire` 4, `ember_pong` 4 through red (the red budget is 4: at it, not over).
- `drift_rock`: 900 frames did not finish in 15 minutes on the interpreter; 360 frames (6 s) were scanned: 2 reversals, not held.
- Limits of the look: 15 s of title and early play per cart, not a whole game; a cart that flashes only in a state the
  presser does not reach (a boss, a death) is not seen; small-area flashes are not counted.

Decisions made here (small, noted): 6 and 4 reversals per 60 frames; step 24/127 and 12/127; 1/8 area; hold the whole
picture (not part of it) because a partial hold would show a picture that no cart drew.

## 7. Cycles of three or more colours (2026-12-25, `fix/undercroft-walk-calm`)

The first build counted only reversals (a move against the cell's last move). A cycle whose moves rarely turn back was not counted often: a 16-step grey ramp sawtooth (`cls(t % 16)` with a ramp palette) reverses once in 16 pictures, yet changes the screen 33 times a second. (A cycle through three colours that are not on one line always turns back at least once in three pictures, so red, green and blue were already held; the TODO line that said otherwise was too pessimistic.)

Rule added, the same on the web (`createColourGuard`), natively (`ColourGuard`) and on the shader paths (they read the picture back and call the same guard): every cell keeps its last 8 anchors (`HIST`, ring buffer). A move that lands within 12/127 (`TOL` 768) on every channel of one of them is a RETURN and counts as a reversal (the red rules, the area of 1/8, the budgets of 6 and 4 in 60 cart frames and the hold are unchanged). Cycles of 3 to 9 colours are covered; a cell moves only when it is 24/127 away from its anchor, so a 16-step ramp has about 5 anchors a cycle.

Measured first (`tools/calm/cycle_scan.cjs`, 27 bundled carts, 600 frames of no input and of a button presser, the examples paint and trail; the shader examples need a GPU): the largest number of large pictures a second that are reversals, with `HIST` 2, 3, 4, 8 and 16, is the same for every cart (cinder_run 7, sunward 5, lantern_wall 4, cairnlight 4, the rest 3 or less): NO bundled game or example has a cycle of three or more colours; the returns add nothing to what the reversals already count. `moved` (any large change) tops at 8 a second (cinder_run), so even the simple rule "count every large change" would not have held these carts, but it would hold every scroll of a contrasty pattern, which is why the rule asks for a return. Pictures before and after (the cart's picture, what Calm showed with the old guard, what Calm shows now; `tools/calm/cycle_compare.cjs`): cinder_run, sunward, lantern_wall, steamworks, warmlings, romis_castle, ember_pong, homefire, glasskey_hall and wyrm_grid, 600 frames each: 0 pictures shown differently, 0 held before and after. The two test carts `tools/calm/cycle_demo16.ember` (16 greys a frame) and `cycle_demo3.ember` (three greys a frame): held 108 and 169 of 300 before, 161 and 179 after (the ramp is the case that changed).

Tests: `display_lut_test.cjs` (ramp, nine colours, three greys, slow and small-area controls, a moving block; two of them fail on the old guard), seven `colour_cycle_*` vector sessions replayed by `pocket_display_test` (20,808 checks, all pass); the existing `colour_flip_*` sessions did not change. Cost: a moved cell is compared with up to 8 anchors (only on a picture that changed with Calm on); not yet measured on the handheld. The shader frames use the same call, still not driven by a test with a real GPU (the section 3.2 gap).
