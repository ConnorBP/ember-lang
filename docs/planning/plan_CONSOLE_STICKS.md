# plan_CONSOLE_STICKS: analog sticks and six more buttons for Ember Pocket carts

**Status:** plan, 2026-12-21. Branch `feat/console-analog-sticks` (worktree `ember-lang-sticks`, from `origin/master`
3a12698). Line references are to that commit.

**Why:** the user, 2026-12-21, for the new 3D first-person block-building game: "Utilize the additional joysticks on our
device for this one." ROADMAP section "New Game: 3D First-Person Block-Building Survival Sandbox", controls list items 1-5.
This plan covers only the console input extension. It is engine work, so it starts now, ahead of the game itself, which
stays queued after Romi's Castle. The user's latest instruction is "get fucking cracking", so the work is staged so
something visible lands after every stage, and each stage is measured before the next one starts.

## 0. Summary

Carts get one new native and six new button numbers:

- `stick(n: i64, axis: i64) -> i64` gives -127..127, already through a deadzone. Stick 0 is the left stick and stick 1
  the right. Axis 0 is X (right is positive) and axis 1 is Y (down is positive, as on the screen). Any other `n` or
  `axis` gives 0.
- `btn`/`btnp` accept 8 X, 9 Y, 10 L1, 11 R1, 12 L2, 13 R2. They are false on a frontend without those buttons, and
  14 or more is false everywhere.

Nothing changes for existing carts: the left stick still sets the D-pad bits, `ec_tick` still latches `buttons & 0xFF`,
golden frame hashes do not move, and saves are untouched. A new C export, `ec_tick_ex(buttons, lx, ly, rx, ry)`, carries a
whole tick of input. `ec_tick(b)` becomes `ec_tick_ex(b & 0xFF, 0, 0, 0, 0)`.

| Decision | Choice | Why |
|---|---|---|
| Transport | a new export `ec_tick_ex`; `ec_tick` unchanged | the `& 0xFF` latch is pinned (plan_RETRO_CONSOLE 2.4, `sec_input`, `stepTicks`); additive exports keep `ec_abi_version` at 1, as `ec_display` did |
| Sticky or per tick | per call: every `ec_tick_ex` carries the full input | no hidden state, so a script or recording reproduces a run exactly |
| Deadzone | in the frontends, one pinned integer formula with shared test vectors | it depends on the device (drift), and a script value is then exactly what the cart reads |
| D-pad fold | kept at the 12,000 raw threshold in every frontend | existing carts unchanged (user requirement) |
| Capability query | none in this step | the cart rule in 2.3 settles the fold ambiguity without one; add it when a cart shows the need |
| L1+R1 look chord | native only. It fires when both shoulders go down within 6 ticks of each other, and both are then hidden from the cart until released | single presses reach the cart with no delay (2.4, 5.4) |
| Runtime version | stays 1.2.0 | precedent: the `lb_*` natives (#18) came after the 1.2.0 bump (#16) without a bump. The bump comes with the first Market cart that calls `stick` (section 12) |
| Replays | none exist in the tree. The scripted `t:mask` input of `console_run` and the headless runner is the only input format, and it grows axis fields (section 7) | nothing to migrate |

## 1. Scope

**In:** the console core (two natives' worth of state, one export), the native SDL frontend (GameController, the
raw-joystick fallback with the ANS13 table, keyboard, the look chord), the web page (Gamepad API, keyboard, pointer-lock
mouse look as an option), `console_run` and `ember_pocket_native --headless` scripts, the docs, the pins, and the tests.

**Not in this step:**

- Analog triggers. `stick(2, ...)` is reserved for them and returns 0.
- A capability query (`pad_caps()` or similar).
- Rumble, gyro, more than one pad, and on-screen touch sticks in the phone shell.
- Mouse look in the native frontend, and an L1+R1 chord on the web (the web has its Screen button).
- `EMBER_POCKET_PADMAP` and support for unlisted pads. That stays in the open ANS13 TODO item, point (2). The raw table
  in 5.3 is written so that item can extend it later.
- A replay or recording file format.

## 2. The cart API (pinned)

### 2.1 `stick(n, axis)`

| Call | Value |
|---|---|
| `stick(0, 0)` / `stick(0, 1)` | left stick X / Y |
| `stick(1, 0)` / `stick(1, 1)` | right stick X / Y |
| any other `n` or `axis` | 0 (`n = 2` is reserved for analog triggers) |

- The value is -127..127. It is 0 inside the deadzone (4.1) and 0 on a frontend without that stick.
- It is latched at the start of the tick, as `btn` is. Reading it again within the tick gives the same value.
- It is a plain `{I, I} -> I` native, registered as native 90 after `lb_my_rank` (89). The shape is already in
  `call_native_typed`, so the interpreter and both JITs take it with no other change. If plan_CONSOLE_JIT Stage 2 has
  landed by then, register it with that stage's `reg<&n_stick>` form.
- It charges no pixel units.

### 2.2 Buttons 8..13

| Bit | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Button | LEFT | RIGHT | UP | DOWN | A | B | START | SELECT | X | Y | L1 | R1 | L2 | R2 |

- X, Y, A and B are positional, in SDL's GameController naming: A bottom, B right, X left, Y top. That is how A and B
  already map.
- L2 and R2 are digital. An analog trigger counts as down past half travel (4.3).
- `btn(b)` is bit `b` of `btn_now` for `b` in 0..13, `btnp(b)` is bit `b` of `btn_now & ~btn_prev`, and anything else is
  false.
- `btnp` edges work across the 14 bits exactly as they do across 8 today.

### 2.3 Rules for carts that read the sticks (they go in the guide, section 6)

1. **The left stick also drives the D-pad bits** (past 12,000 of 32,767 raw), and on keyboards WASD and the arrow keys
   drive both the D-pad and a stick (6.3). A cart that reads the sticks therefore treats the D-pad as movement only
   while both sticks read 0 on that tick. Otherwise one push would count twice.
2. **Fallback without sticks:** the touch shell and D-pad-only pads report 0 on both sticks and never set bits 8..13.
   Every action must stay reachable with buttons 0..7. For example, the D-pad turns and moves, and holding a button
   switches the D-pad to look (ROADMAP). Treat 8..13 as shortcuts.
3. **L1+R1 pressed together is reserved on native builds** for the screen-look chord (5.4). A cart may see the first
   shoulder for up to 6 ticks before the chord is recognised. After that, neither shoulder reaches the cart until both
   are released. Do not bind an action that cannot be undone to a single shoulder tap if it matters when the player
   meant the chord.

### 2.4 What `btn`/`btnp` see around the look chord (native)

Here L1 goes down on tick t and R1 on tick t+k:

- If k is 0..6, ticks t..t+k-1 show L1 held, with `btnp(10)` on tick t. From tick t+k until both shoulders are up, both
  bits are clear. `btnp(10)` and `btnp(11)` do not fire again until a fresh press after the release, and the look
  cycles once, on tick t+k.
- If k is more than 6 (one shoulder held longer), both bits reach the cart and the look does not change. This is a
  gameplay combo.

## 3. The core (`console/core`)

### 3.1 The ABI

```c
EC_API int ec_tick_ex(int buttons, int lx, int ly, int rx, int ry);   // ember_console.hpp, next to ec_tick (line 87)
```

- `buttons` is latched as `buttons & 0x3FFF`, bits 0..13. Each axis is clamped to -127..127, so -128 and anything wider
  clamp, and nothing wraps.
- The return value is `ec_tick`'s: 0 OK, 1 TRAPPED, 2 IDLE.
- `ec_tick(int b)` (console_abi.cpp:48) becomes `ec_tick_ex(b & 0xFF, 0, 0, 0, 0)`, which is byte-for-byte today's
  behaviour, axes zeroed.
- Add `_ec_tick_ex` to `EC_EXPORTS` (CMakeLists.txt:3252). `ec_abi_version()` stays 1.
- Under the house rule every parameter is an `int`, so JS never needs a BigInt.
- Inside the core: `runtime_tick(int buttons)` (console_runtime.cpp:763) and `device_begin_tick(uint32_t)`
  (console_device.cpp:82) take the axes as well, as `runtime_tick(int buttons, const int8_t axes[4])` or an `Input` struct.

### 3.2 Device state

- `Device` (console_internal.hpp:100) gains `int8_t axes[4]` (lx, ly, rx, ry), next to `btn_now`/`btn_prev`.
- `device_begin_tick` stores the clamped axes and `btn_now = buttons & 0x3FFF`.
- `n_btn`/`n_btnp` (console_device.cpp:571-574) accept `b < 14`.
- `n_stick` reads `axes[n * 2 + axis]` for `n` and `axis` in 0..1, and returns 0 otherwise.

### 3.3 Lifecycle

| Event | Buttons and axes |
|---|---|
| cold start (`ec_load` FRESH, FORCE_COLD, `ec_reset`) | `device_reset` zeroes `btn_now`, `btn_prev` and `axes`. Update the comment at console_internal.hpp:133 ("input 0" covers the axes) |
| hot swap (PRESERVED) | kept, like `btn_now`/`btn_prev` today |
| `ec_tick` after an `ec_tick_ex` with axes | axes are 0 on that tick (per call, no stickiness) |

### 3.4 Determinism, recordings, saves

- A tick's input is exactly the five `ec_tick_ex` arguments after masking and clamping. The same seed and the same
  sequence of calls give the same frames, units, audio and saves on the interpreter, the x64 and AArch64 JITs, wasm and
  wasm2js. The deadzone, the D-pad fold, the chord filter and mouse gain all happen in the frontends, before the call,
  so they are not part of the core's determinism.
- There is no replay or recording format in the tree (searched 2026-12-21: no input recorder in `web/console`,
  `console/native` or the tools). The scripts of section 7 are the input format. A future recorder records the five
  arguments per tick and nothing else.
- Saves: input never touches `saves`, `save_dirty`, the `.epsav` format or the web save store. Test 9.1 (j) pins this.

## 4. The contract shared by every frontend

### 4.1 Deadzone (pinned integer formula)

The raw value `r` is -32768..32767: an SDL axis directly, or on the web `Math.round(clamp(f, -1, 1) * 32767)`.

```
axis_value(r, dz):           // dz = deadzone in raw units, 0..32766
  a = min(|r|, 32767)
  if a <= dz: return 0
  v = ((a - dz) * 127 + (32767 - dz) / 2) / (32767 - dz)    // integer division, operands >= 0
  return r < 0 ? -v : v                                      // 0..127, 127 exactly at full travel
```

- The deadzone is per axis (axial), so drift on the axis not being pushed is cut away.
- The default is `kStickDeadzone = 4096` (12.5%). It is provisional until the ANS13 measurement (section 11).
  `EMBER_POCKET_STICK_DEADZONE` (raw units) overrides it natively, and the web uses the same constant.
- Test vectors in `console/tests/stick_vectors.json` hold `{r, dz, v}` rows: both signs, 0, plus or minus dz, dz+1,
  32767, -32768, dz 0 and dz 32000. The C++ test (9.4) and the web test (9.3) both read them.
- The script fields of section 7 are post-deadzone values, so they go straight into `ec_tick_ex`.

### 4.2 D-pad fold

The left stick's raw X and Y set LEFT, RIGHT, UP and DOWN. The right stick never folds. Until 2026-12-27 each axis did so
for itself, past plus or minus 12,000. A thumb that pushed UP 25 degrees askew then pressed UP and, a tick or two later, a
side: two steps in every game that moves on a grid. Now two things decide, with a memory of the tick before
(`pad_map.hpp fold_dirs`, `app.js foldDirs`, the same integers):

- **Travel.** An axis is pressed past 12,000 (37%) and stays down to 8,800 (27%).
- **Share.** The weaker axis counts only past 3/5 of the stronger one (31 degrees off the straight push) and stays down to
  2/5 (22 degrees). A thumb that goes round the stick finds each diagonal 37 degrees wide.

Pushes up to 30 degrees askew with 3% of noise gave two directions in 27% of the cases, and now in 6%; a push within 15
degrees of the diagonal still gives the diagonal in 99%. A smaller share (1/2 and 1/3, a sector of 45 degrees) left 18%.
The D-pad on the glass (web and native) uses the same share, and the Plus shell's left stick on the glass folds as well.
Vectors: `fold` and `fold_paths` in `console/tests/stick_vectors.json`, read by the C++ and the web test.

### 4.3 Triggers

L2 and R2 are down when the trigger axis (SDL GameController) is above 16,384, or when the button (raw joystick, web
`pressed`) is pressed. On the web, `value > 0.5` also counts.

### 4.4 Keyboard (native and web alike)

| Input | Keys | Notes |
|---|---|---|
| D-pad | arrows, WASD | unchanged |
| left stick | W A S D | full deflection (plus or minus 127) per key; opposite keys cancel; also still the D-pad |
| right stick | arrow keys | full deflection; also still the D-pad |
| A / B / START / SELECT | unchanged (Z, J, Space / X, K / Enter / Shift) | |
| X / Y | C / V | the X key is already B |
| L1 / R1 | Q / E | no look chord from the keyboard (F3 on native) |
| L2 / R2 | R / F | |

- None of these collide with existing keys. Native uses M, Esc, F1, F3 and F11 (pocket_sdl.cpp:699-721), and the web
  uses KeyM in a sheet (app.js:2155).
- A key tap shorter than a tick still reaches one tick, through the existing latch, and that covers the stick axes too.

## 5. Native SDL frontend (`console/native`)

### 5.1 The SDL-free core: `console/native/pad_map.hpp`

The mapping moves out of `InputState::poll_buttons` (pocket_sdl.cpp:263-299) into pure functions, so that a fake
controller can test it without SDL (9.4). This follows the pattern of `PointerSet` (shell_layout.hpp) and
`pocket_audio.hpp`.

```cpp
struct PadFrame { int bits = 0; int axes[4] = {0, 0, 0, 0}; };            // bits 0..13; lx, ly, rx, ry
struct ControllerSnap { bool button[21]; int16_t axis[6]; };             // indexed by SDL_GameControllerButton / Axis values
struct RawSnap { std::string name; bool button[32]; int16_t axis[8]; uint8_t hat0; int naxes, nbuttons; };
int axis_value(int raw, int dz);                                         // 4.1
PadFrame map_controller(const ControllerSnap&, int dz);
PadFrame map_raw(const RawSnap&, int dz);                                // picks the layout of 5.3 by name
class LookChord { public: int filter(int pad_bits, int all_bits, bool* cycle); /* 5.4 */ };
```

`pocket_sdl.cpp` fills the snapshots from SDL. Only the calls below are used, and all of them exist in SDL 2.0.9, the
ANS13 sysroot's headers: `SDL_GameControllerGetButton`/`GetAxis`, `SDL_JoystickGetButton`/`GetAxis`/`GetHat`,
`SDL_JoystickName`, `SDL_JoystickNumAxes`/`NumButtons`.

### 5.2 GameController path

- Buttons: A, B, START, BACK and the D-pad as today. Add X to bit 8, Y to 9, LEFTSHOULDER to 10 and RIGHTSHOULDER to 11.
- Triggers: TRIGGERLEFT above 16,384 sets bit 12, and TRIGGERRIGHT sets bit 13. The ANS13 maps its digital triggers
  (`lefttrigger:b6`) to these axes, and SDL reports 32,767 when they are down.
- Axes: LEFTX, LEFTY, RIGHTX and RIGHTY through `axis_value`. SDL's mapping already undoes the ANS13's crossed Y axes.
- GUIDE stays the menu chord (pocket_sdl.cpp:306-311).

### 5.3 Raw-joystick fallback

| Layout | Chosen when | Buttons | Axes |
|---|---|---|---|
| `ans13` | `SDL_JoystickName == "play_joystick"` | A b0, B b1, X b3, Y b2, L1 b4, R1 b5, L2 b6, R2 b7, SELECT b8, START b9, D-pad up/down/left/right b14/b15/b16/b17 | lx a0, ly a3, rx a2, ry a1 |
| `generic` | any other pad | today's guess, unchanged: hat 0, A b0, B b1, START b7, SELECT b6 | lx a0, ly a1, no right stick |

- The `ans13` row is the firmware's own `gamecontrollerdb` line for `play_joystick` (tools/ans13/test_launcher.sh:69).
- Today the raw path reads b6/b7 as SELECT/START, which on the ANS13 are the triggers. That only bites when the
  firmware mapping is missing, and the `ans13` row fixes it.
- At start-up and on every hot-plug the frontend prints one line, unless `--quiet`:
  `PAD name="..." guid=... path=controller|raw-ans13|raw-generic dz=4096`. This was asked for in ANS13 TODO point (2).

### 5.4 The L1+R1 look chord (`LookChord::filter`)

It replaces `look_chord()` and `look_chord_prev` (pocket_sdl.cpp:301-305, 847-851).

- The input is the pad's own L1/R1 bits (controller or raw `ans13`; never the keyboard) plus all bits. The output is
  the cart's bits.
- State: the tick count since the first shoulder went down while the other was up, and a `latched` flag.
- If both pad shoulders are down, `latched` is false and the second came down at most 6 ticks
  (`kLookChordWindow = 6`) after the first, or on the same tick: set `*cycle` and set `latched`.
- While `latched`, clear bits 10 and 11 from the output. `latched` clears on the first tick both pad shoulders are up.
- The result is exactly 2.4. `cycle_look()` runs on `*cycle`, as F3 does.

### 5.5 Keyboard, the tick call and the art

- `InputState::handle_key` (pocket_sdl.cpp:243-261) gains the keys of 4.4: the six button keys, and WASD and arrows as
  key axes.
- The tick (pocket_sdl.cpp:844-894) builds:
  `PadFrame f = pad | keys | scripted`, with bits ORed and axes summed then clamped to -127..127.
- The menu chord masking is unchanged, the look chord filter runs, and then
  `ec_tick_ex(cart_bits, f.axes[0], f.axes[1], f.axes[2], f.axes[3])`.
- `last_buttons` and `border_state.pressed_bits` (the shell art) stay `& 0xFF`. The art has no X, Y or shoulder parts.

### 5.6 Measurement aids (for section 11)

- `EMBER_POCKET_STICK_DEADZONE=N` overrides the deadzone (raw units, 0..32766; anything else is ignored with a warning,
  as with `EMBER_POCKET_AUDIO_RATE`).
- `EMBER_POCKET_PAD_LOG=1` prints, once a second, `PADRAW a0=.. a1=.. a2=.. a3=.. min=[..] max=[..]` over the last second
  of raw axes. That is what the device measurement reads.

## 6. Web (`web/console`)

### 6.1 Structure

- A new pure block in app.js between the marker lines `// ---- stick input: begin ----` and
  `// ---- stick input: end ----`, holding `makeStickInput(env)`. It is the pattern of the virtual pad block that
  pad_input_test.cjs slices. No new file, so the PWA asset list and the stage script do not change.
- `env` supplies `getGamepads()`, `keysHeld()` (the existing `keysDown` set plus the latched codes), `pointerLocked()`
  and `log(msg)`.
- `poll()` returns `{ bits, axes: [lx, ly, rx, ry] }` and consumes the mouse accumulator. Each tick calls it once.

### 6.2 Gamepad API

- The pad used is the first connected one with `mapping === 'standard'`. A pad with another mapping is ignored, and the
  Log says so once, with its id.
- Buttons 0 A, 1 B, 2 X, 3 Y, 4 L1, 5 R1, 6 L2, 7 R2 (4.3), 8 SELECT, 9 START, 12-15 D-pad up/down/left/right. Button 16
  (guide) is ignored.
- Axes 0..3 go through `axis_value` after scaling to raw (4.1), and the left stick folds (4.2).
- The gamepad does not depend on keyboard focus, so it plays the cart while the editor has focus. A gamepad never
  types.
- Gamepad SELECT+START feeds the existing menu chord (app.js:1926-1946) like the keys.

### 6.3 Keyboard

- `KEYMAP` (app.js:1690-1693) gains `KeyC: 8, KeyV: 9, KeyQ: 10, KeyE: 11, KeyR: 12, KeyF: 13`.
- The block maps `KeyA`/`KeyD`/`KeyW`/`KeyS` to the left stick's X/Y at -127/+127, and the arrow keys to the right
  stick's. The keys keep their D-pad bits (4.4).
- `keyActive()` and the `preventDefault` rule are unchanged.

### 6.4 Pointer-lock mouse look (an option; the last stage, cuttable)

- A "Mouse look" checkbox goes in the keymap card (index.html:83-110). It is saved in `localStorage['ep.mouseLook']`,
  off by default, and hidden on touch-only devices (`(any-pointer: fine)` false) and in embed mode.
- When it is on, a click on the screen canvas while a cart runs calls `requestPointerLock()`. Esc leaves (the browser
  does this).
- While locked: `mousemove` `movementX`/`movementY` accumulate. Each `poll()` adds `round(acc * 4)`
  (`MOUSE_LOOK_GAIN = 4` stick units per CSS pixel) to the right stick, clamped, and zeroes the accumulator. That is
  lossy at saturation, so a flick never keeps turning after the mouse stops.
- The left mouse button is R2 and the right button L2. `contextmenu` is prevented while locked.

### 6.5 The frame loop and the test hook

- `const hasEx = typeof M._ec_tick_ex === 'function'` is feature-detected after every module load. An old cached module
  keeps working on `_ec_tick`.
- Frame loop (app.js:1926-1949): `rawB = held() | latched | f.bits`. Then
  `hasEx ? M._ec_tick_ex(b, ax[0], ax[1], ax[2], ax[3]) : M._ec_tick(b & 255)`.
- `stepTicks(bits, n, axes)` (app.js:575-590) takes an optional `[lx, ly, rx, ry]` and masks with `0x3FFF` on the
  `_ec_tick_ex` path.
- `web/console/dev/mock_console.js` gains `_ec_tick_ex`, delegating to its `_ec_tick`, so the dev page runs the new
  path.

### 6.6 Page text

- The keymap card gains rows for the left stick (WASD), the right stick (arrows, or the mouse with Mouse look), X/Y C/V,
  L1/R1 Q/E and L2/R2 R/F, plus a "Gamepad: any standard controller" row.
- Also update the shell `aria-label` (index.html:24), `docsKeysNote` (index.html:243) and the Docs panel's
  `buttonsWidget` (ide_docs_ui.js:1302-1310: 14 buttons, with the extra `.dx-pb-*` classes in ide_docs.css).

### 6.7 Embed and phone

- Embed mode keeps the keyboard and gamepad. Whether a cross-origin frame gets the Gamepad API is up to the embedding
  page's `allow` attribute, and the plan does not change the embed snippet. Mouse look is hidden there.
- The phone shell is unchanged: no sticks and no extra buttons, so a cart falls back (2.3).

## 7. `console_run` and the headless runner (scripted axes)

### 7.1 Grammar

An entry is `t:mask` (as today) or `t:mask:lx:ly:rx:ry`. Entries are separated by `,`, as today.

- The `mask` may use bits 0..13.
- Each axis is -127..127 and is used as is (post-deadzone, 4.1). Anything else is bad usage: `console_run` exits 2 and
  `ember_pocket_native` prints `error: invalid --input`.
- An entry holds from its tick until the next entry, axes included. A 2-field entry sets the axes to 0.
- **Scripts do not fold.** The script is the post-frontend input, so `lx = -127` with mask 0 is a state real hardware
  never produces. A script that models a pad sets the D-pad bits itself (`0:1:-127:0:0:0` is the left stick pushed
  left). The 9.5 probe test includes one such folded case, so a cart that double-counts the fold (rule 2.3.1) fails in
  a bot run as it would on the device.
- Old scripts parse to the same masks. A repo-wide grep on 2026-12-21 found no script mask above 255.
- Each tool keeps its tick base: `console_run` counts from 1 (2.19), and `pocket_host` and the windowed `--input` count
  from 0.

### 7.2 One parser

- A new header, `console/tools/input_script.hpp`, holds `bool parse_input_entry(const std::string&, int* tick,
  ScriptFrame* out)` with strict digits and the range checks. ScriptFrame is `{mask, axes[4]}`.
- `console_run.cpp` `parse_input` (lines 67-90) keeps its presets (`std`, `hello`, `home`, `none`) and calls it.
  `pocket_host.cpp` `parse_input_spec` (lines 104-123) calls it too, and keeps its no-negative-tick rule.
- Both pocket_host and console_run already include `console/tools`.
- Both runners call `ec_tick_ex(mask & 0x3FFF, axes...)` every tick. `--help` and the usage text (console_run.cpp:4,
  179; pocket_host.cpp:69) show the 6-field form.

## 8. Docs and pins to update (the inventory)

| File | Change |
|---|---|
| `console/core/ember_console.hpp` | `ec_tick_ex` declaration |
| `console/core/console_abi.cpp` | `ec_tick` delegates; `ec_tick_ex` |
| `console/core/console_internal.hpp` | `axes`; `device_begin_tick`/`runtime_tick` signatures; "Registers the 89 console natives" becomes 90; the `device_reset` comment |
| `console/core/console_device.cpp`, `console_runtime.cpp` | 3.2 and 3.3; `reg(m, "stick", &n_stick, I, {I, I}); // 90` |
| `CMakeLists.txt` | `_ec_tick_ex` in `EC_EXPORTS`; the new ctests `pocket_pad`, `pocket_pad_window` and `console_run_sticks` (9.4, 9.5). The web test of 9.3 is a line in `tools/check_console_web.sh` |
| `console/tests/console_headless_test.cpp` | `kConsole[89]` becomes 90 with `"stick"`; the new section (9.1) |
| `web/console/editor.js` NATIVES, `web/console/ide_lex.js` | a `stick` row and name. ide_logic_test requires them equal and compiles a call to every row |
| `docs/guide/40-console/00-ember-pocket.md` | section 3 Input: the `stick` row, and "outside 0..7" becomes 0..13. Section 6: the 14-bit table, the keys of 4.4, the gamepad, the rules of 2.3 and one short example (docs_examples_test compiles it). Line 118: L1+R1 is a quick press of both |
| `web/console/ide_docs_data.js` | regenerate with `node tools/embed_console_docs.cjs`. It is 283,540 bytes against the 327,680 cap, room for the new text |
| Docs Insert pins (checked 2026-12-21) | see below |
| `web/console/index.html`, `app.js`, `ide_docs_ui.js`, `ide_docs.css`, `dev/mock_console.js` | section 6 |
| `docs/planning/plan_RETRO_CONSOLE.md` | 2.4 (14 bits and `ec_tick_ex`), 2.5 (the `stick` row), 2.15 (the `ec_tick_ex` row), 2.19 and 2.20 (the grammar), 4.B.6 (gamepad, keys, mouse look) and the 4.C.6 grep list (`stick`) |
| `docs/LINUX_HANDHELD.md` controls table (lines 195-207), `tools/ans13/README.txt` | the sticks, the six buttons, and the chord window |
| `tools/market/ai_reviewer.cjs:38`, `functions/api/v1/[[route]].js:43` | `'stick'` in both `EMBER_NATIVES` copies |
| `web/console/ember_console.js`, `ember_console_js.js`, `console/web_module_inputs.txt` | rebuild both modules and re-stamp (core and CMake change) |
| `docs/ROADMAP.md`, `TODO.md` | progress per stage (section 10) |

**Docs Insert pins** (checked 2026-12-21):

- `console/tests/docs_ui_test.cjs:56` pins `Input: 2`. It becomes 3.
- The guide's section 3 signature must equal editor.js's character for character: `stick(n: i64, axis: i64) -> i64`
  (`docs_ui_test.cjs:68-72`).
- Insert gives `stick(n, axis)` through `nativeTemplate`. The probe call is `stick(1, 1)` through `nativeProbe`, and it
  compiles, so no `PROBE_CALLS` entry is needed (ide_docs_ui.js:126-137).
- If an example goes under section 3 Input, it must be an ember block of at most 14 lines that calls an Input native
  (`docs_ui_test.cjs:74-76`).
- The Docs panel's `buttonsWidget` has no test pin.

## 9. Tests

Every check below names the **control**: the one-line mutation that must make it fail. Before a stage is called done,
the implementer applies each control once, sees the named check fail, reverts it, and lists the results in the stage's
commit message. Controls are never committed.

### 9.1 Core unit tests: `console_headless_test.cpp`, a new section "sticks" after `sec_input`

These run in both `console_headless` and `console_headless_jit`, so the interpreter and the JIT are both covered.

**The probe cart (one spec, used by every test and by the device check):** `console/tests/fixtures/stick_probe.ember`.

- Every tick it stores `stick(n, a)` for n and a in 0..2 in `g_ax[9]`, and the `btn` and `btnp` masks of bits 0..15 in
  `g_held` and `g_press`. The test reads them with `debug::read_global_i64` and `read_global_field_i64`.
- It draws two rings, with a dot at centre + value / 8 for each stick, and 14 labelled boxes lit while held. So the frame
  FNV depends on the input, and the device check needs no log.
- It traces one line, `S lx ly rx ry held press`, only on ticks where one of those values changed. The log holds 8,192
  bytes.
- It reads and writes no saves, and has no `@on_reload`.

| # | Check | Control |
|---|---|---|
| a | `ec_tick_ex(0, 100, -50, 127, -127)`: the four `stick` values are exact | `n_stick` returns 0 |
| b | -128, 500 and -500 clamp to -127, 127 and -127 | remove the clamp (-128 reads -128) |
| c | `stick(2, 0)`, `stick(0, 2)` and `stick(-1, 0)` are 0 | drop the range check |
| d | bits 8..13 held and pressed: `btn` and `btnp` edges exactly like `sec_input`'s A sequence (16, 16, 0, 16), per bit | restore `b < 8` in `n_btn` |
| e | bit 14 set in `ec_tick_ex` gives `btn(14)` false | latch `& 0xFFFF` |
| f | `ec_tick(0x100 \| 16)` still latches only A (the existing check stays) and zeroes axes after an `ec_tick_ex` with axes | make the axes sticky (do not zero in `ec_tick`) |
| g | cold start (`ec_reset`) zeroes the axes; a hot swap keeps them | skip the axes in `device_reset` |
| h | `validate_native_shapes` passes and the native list equals `kConsole` with `stick` | unregister `stick` |
| i | the same 60-tick axis script gives the same frame FNV on two runs, and under `--backend jit` the same FNV as the interpreter | none: this is a parity check, and the JIT gate is its control |
| j | 60 ticks of full-range input with the probe: `ec_saves_dirty()` stays 0 and `ec_saves()` is unchanged | have `device_begin_tick` write `saves[0]` |

### 9.2 Node ABI test: `console_abi_test.cjs`

This runs on wasm and on wasm2js through the gate (`tools/check_console_web.sh`, as a scratch copy only).

| Check | Control |
|---|---|
| `typeof M._ec_tick_ex === 'function'` | drop `_ec_tick_ex` from `EC_EXPORTS` |
| the 9.1 a/b/d values through JS `int` arguments, negatives included | pass the axes as `uint8` in the core (sign lost) |
| golden FNVs unchanged (the existing golden checks run over `ec_tick`) | none: `golden.txt` stays byte-identical, and `git diff --exit-code console/tests/golden.txt` is a stage gate |

### 9.3 Web test: `console/tests/stick_input_test.cjs <REPO>` (new; a line in the gate next to pad_input_test)

It slices the marker block from app.js (6.1) and runs it in a vm with a fake `navigator.getGamepads`, a fake key set and
fake pointer lock.

| Check | Control |
|---|---|
| every row of `stick_vectors.json` through the JS `axis_value` | an off-by-one in the rounding term |
| standard pad: axes `[0.5, -1, 0.2, 0.9]` give the vector values; axis 0 at 0.5 sets the RIGHT bit | do not fold |
| standard pad buttons 2..7 give bits 8..13; trigger `value 0.6, pressed false` sets L2 | drop the `value > 0.5` test |
| a non-standard pad is ignored (bits 0, axes 0) and logged once | accept any mapping |
| KeyW gives ly -127 (and the existing UP bit is in `KEYMAP`); A+D give lx 0; ArrowLeft gives rx -127; KeyQ gives bit 10 | map arrows to the left stick |
| pointer locked, `movementX` 10 then nothing: rx 40 on the first poll, 0 on the second; not locked: 0 | keep the accumulator |
| the left mouse button while locked sets bit 13 (R2) | swap L2 and R2 |
| app.js calls `_ec_tick_ex` in the frame loop and in `stepTicks`, behind the feature test (static check on the source) | call `_ec_tick` only |

### 9.4 Native test with a fake controller: `console/tests/pocket_pad_test.cpp` (ctest `pocket_pad`, no SDL)

It drives `pad_map.hpp` with hand-built `ControllerSnap`/`RawSnap` values (the fake controller). It builds wherever
`ember_pocket_native` builds, the aarch64 cross build included.

| Check | Control |
|---|---|
| `stick_vectors.json` through the C++ `axis_value` (the same file as 9.3) | the same rounding mutation |
| controller: X, Y, L1, R1 give bits 8..11; TRIGGERLEFT 20000 sets bit 12; 10000 does not | threshold 0 |
| controller: LEFTX -20000 gives the LEFT bit and lx < 0; RIGHTY 32767 gives ry 127 and no D-pad bit | fold the right stick |
| raw `play_joystick`: a3 -32768 gives ly -127 and UP; a1 32767 gives ry 127; b14..b17 give the D-pad; b8/b9 give SELECT/START; b6/b7 give bits 12/13 | swap a1 and a3 in the `ans13` row |
| raw unknown name: today's generic map exactly (hat, b0/b1/b7/b6, a0/a1), rx and ry 0 | route every pad to `ans13` |
| chord, same tick: cycle once; bits 10 and 11 clear until both are up | no mask |
| chord, L1 then R1 after 4 ticks: L1 delivered for 4 ticks with one `btnp`, then masked; cycle once | window 0 |
| L1 held 20 ticks, then R1: no cycle, both delivered | no window (any overlap cycles) |
| boundary: R1 6 ticks after L1 cycles; R1 7 ticks after L1 does not | `<` for `<=` in the window test |
| after a chord, release R1 only, press it again: no second cycle and still masked | clear `latched` on either release |
| keyboard L1 (Q) and pad R1: no cycle | feed keyboard bits to the chord |

**Required: `pocket_pad_window`** (ctest, a small bash script next to the test). It runs the real windowed binary under
`SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy` with `--no-audio --ticks 12 --cart <probe file>` and
`--input "0:0:0:0:127:0,6:1025:-127:0:0:0"`. It checks that the probe's trace shows rx 127 from tick 0, and from tick 6
L1 and LEFT with lx -127 (the left stick pushed left, folded as in 7.1). L1 is alone, so there is no chord. The way `console/linux/test_display_gl.sh` (lines 86-87) drives the
windowed binary is the model. If the dummy driver cannot open a window on a host, use `offscreen` as that script
does. Exit 77 (SKIP) only where the binary was built without SDL2.

| Check | Control |
|---|---|
| the windowed loop passes scripted axes and bits 8..13 to the cart | call `ec_tick(cart_buttons)` in the windowed loop |

This drives the windowed tick, the chord filter and the call, but not the SDL-to-snapshot adapter in `pocket_sdl.cpp`.
Without the optional e2e below, only the device check (section 11) covers that adapter, so it is kept to the few
lines of 5.1 and reviewed against the table in 5.3.

**Optional, cut first if it runs long:** `pocket_pad_e2e`. The real windowed binary runs under `SDL_VIDEODRIVER=dummy`
with `--no-audio` and a test-only `--fake-pad gc|ans13:SCRIPT` that attaches an SDL virtual joystick and drives its raw
buttons and axes per tick. The test checks the probe cart's LOG lines.

- It is compiled only where `SDL_VERSION_ATLEAST(2, 24, 0)` (virtual joysticks need 2.0.14; naming one
  `play_joystick` needs 2.24's `SDL_JoystickAttachVirtualEx`).
- It exits 77 (SKIP) elsewhere, the SDL 2.0.9 sysroot build included.
- Control: break the SDL adapter (read `SDL_CONTROLLER_AXIS_LEFTY` for ry).

### 9.5 Script tests: ctest `console_run_sticks` (new, a small bash script under `tools/perf/` or `console/tests/`)

| Check | Control |
|---|---|
| `console_run stick_probe.ember --ticks 5 --input "1:0:0:0:127:-127,3:256" --watch ...` prints rx 127, ry -127 on ticks 1..2, and axes 0 with `btn(8)` on ticks 3..5 | ignore fields 3..6 |
| `--input "1:0:0:0:128:0"` exits 2 | no range check |
| folded case `--input "1:1:-127:0:0:0"`: the probe sees LEFT and lx -127 on the same tick | none (it pins the script convention of 7.1) |
| `--input std` on last_ember prints the same `fnv=` as before (the golden) | none (parity) |
| `ember_pocket_native --headless --cart <probe file> --input "0:0:-127:0:0:0"`: the probe's trace shows lx -127 | drop the axes in `run_headless` |

Do not run `console/linux/test_headless.sh`, `test_live_run.sh` or `test_qemu_aarch64.sh` for this. Note that
`ctest -R console_headless` also matches `linux_console_headless` (test_headless.sh), so always anchor the pattern:
`ctest -R '^(console_headless|console_headless_jit|pocket_pad|pocket_pad_window|console_run_sticks)$'`. The native
targets need a build configured with `-DEMBER_BUILD_POCKET_NATIVE=ON` (CMakeLists.txt:3031).

### 9.6 Unchanged controls (stage gates)

- `git diff --exit-code console/tests/golden.txt`.
- `linux_save_format` passes, and `save_format.hpp` is untouched.
- The `sec_input` checks are untouched, and every shipped cart's `console_run --input std` FNV is unchanged.
- The aarch64 old-glibc build compiles and passes under `console/linux/test_qemu_oldglibc.sh --build-dir <dir>`. This
  proves the SDL 2.0.9 headers take the new pocket_sdl code.

## 10. Stages (each ends with a commit, ROADMAP and TODO updated)

| Stage | Content | Visible result | Gate |
|---|---|---|---|
| 1. Core and scripts | section 3, section 7, the probe fixture, 9.1, 9.5, `EC_EXPORTS`, 9.2, both web modules rebuilt and re-stamped, the core pins of section 8 | `console_run stick_probe.ember --input "1:0:0:0:127:0"` moves a dot | anchored ctest of 9.5; the web gate as a scratch copy, rc 0 with no `::error`; 9.6 |
| 2. Native | section 5, 9.4 (`pocket_pad`, `pocket_pad_window`), `LINUX_HANDHELD.md`, `tools/ans13/README.txt`, both web modules rebuilt and re-stamped (its ctests edit `CMakeLists.txt`) | the probe on a desktop pad, and on the ANS13 by the main session (section 11) | `pocket_pad` and `pocket_pad_window`; the 9.6 QEMU build; the stamp check |
| 3. Web | 6.1-6.3, 6.5, 6.6, 9.3, the guide, `ide_docs_data.js`, the editor pins, the Market name lists | the page plays the probe with a gamepad and with WASD and arrows | the web gate (scratch copy) |
| 4. Mouse look | 6.4 and its 9.3 rows | pointer-lock look on the probe | the web gate |
| 5. (optional) e2e | `pocket_pad_e2e` | none | SKIP is acceptable only on SDL older than 2.24 |

- Stage 1 comes first because everything else calls `ec_tick_ex`. Stages 2 and 3 can then run in parallel worktrees.
- **The web-module stamp.** `tools/console_inputs_hash.sh` hashes `src/`, `extensions/`, `console/core/`, the cart
  bundles, `CMakeLists.txt` and the two build scripts. It does not hash `console/native/`, `console/tools/`,
  `console/tests/` or `web/console/`. So every stage that edits `CMakeLists.txt` or `console/core/` rebuilds both modules
  (`tools/build_console_web.sh --no-test`, then with `--fallback`) and re-stamps: Stage 1 always, Stage 2 for its ctests,
  Stage 5 if it is done. Stage 3 touches no hashed input. If Stages 2 and 3 run in parallel, only Stage 2 moves the
  stamp, so the merge cannot conflict on it.
- Stage 4 is the first thing to cut if time runs short.
- The probe cart (spec in 9.1) is also the device check's cart.

## 11. Device check on the ANS13 (the main session; implementers do not SSH)

1. Run the probe (`ember_pocket_native --cart <stick_probe.ember>`) with `EMBER_POCKET_STICK_DEADZONE=0` and
   `EMBER_POCKET_PAD_LOG=1`.
2. Leave both sticks at rest for 10 s, then flick each one in each direction 5 times. Record per axis the centre range
   (min..max at rest) and the full-travel extremes.
3. Set `kStickDeadzone` to 1.5 times the largest centre excursion over the four axes, rounded up to a multiple of 512, and
   never below 2048. Record the numbers in the ROADMAP section.
4. Check that the triggers are digital (bits 12/13 only, ry and rx unaffected), that a quick L1+R1 cycles the look once,
   that L1 held then R1 does not, and that `PAD path=controller` is printed. Then check with the firmware mapping
   hidden (`SDL_GAMECONTROLLERCONFIG` unset, no db file) that `path=raw-ans13` gives the same probe readings.

## 12. User decisions (each has a recommended default; work proceeds on it unless the user says otherwise)

1. **L1+R1 stays reserved for the screen look on native builds**, so a cart cannot use a quick L1+R1 as a combo.
   Default: keep it, with the 6-tick window. Alternative: move the look chord to SELECT+L1.
2. **Keyboard letters for X, Y, L1, R1, L2, R2:** default C, V, Q, E, R, F.
3. **Mouse look is opt-in** (as asked), with gain 4.
4. **The runtime version stays 1.2.0** until the first Market cart that calls `stick` ships. That cart's release bumps
   it to 1.3.0 (10300) in `ember_console.hpp`, `tools/market/crypto.cjs` and `functions/api/v1/[[route]].js`, with the
   tests that pin 10200, and publishes with `min_runtime_version: 10300`. Until then no Market cart calls `stick`. `'stick'`
   still joins both reviewer name lists (section 8), because they record which natives a cart uses and do not gate on
   versions. A community cart that calls it before the bump fails to compile on 1.2.0 devices. That is accepted until
   the bump.
5. **The physical D-pad is ignored for movement while any stick is off-centre** (rule 2.3.1). That rules out, say,
   moving with the stick while picking a hotbar slot with the D-pad, because the cart cannot tell a D-pad press from the
   fold. Default: accept it for now. Bits 14..17 stay reserved, so a later step can pass the unfolded physical D-pad
   there through `ec_tick_ex` with no new export, if the game needs it.

## 13. Risks

| Risk | Mitigation |
|---|---|
| A stick-aware cart double-counts the folded D-pad | rule 2.3.1 in the guide and in the probe |
| ANS13 stick drift is larger than 4096 | measured in section 11 before the game's controls are tuned; the env override needs no rebuild |
| The first shoulder of a chord leaks to the cart for up to 6 ticks | pinned in 2.4 and documented; user decision 12.1 |
| The SDL 2.0.9 sysroot lacks an API the frontend uses | 5.1 lists only 2.0.0-era calls; the QEMU old-glibc build is a gate (9.6) |
| A cached old web module lacks `_ec_tick_ex` | feature-detected (6.5); it falls back to 8 buttons and no sticks |
| Mouse look feels wrong | stage 4 is separate and cuttable; the gain is one constant |
